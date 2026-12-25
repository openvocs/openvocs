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
#       What each commit of a branch support/<major>.<minor> has to keep, see
#       RELEASE_POLICY.md, section 6. Run by scripts/ci.sh lint-scripts (and
#       lint) for these branches and merge requests to them:
#
#           scripts/check_support.sh support/<major>.<minor> [BASE]
#
#       - the version is one of this line, and the line is in abi/lts_lines
#       - the baseline of the ABI is the one of the .0 release, unchanged
#       - the first section of changelog.md is "Unreleased" or the one of the
#         version, has an entry, and none below "### ADDED"
#       - BASE (commit a merge request starts from): changes of src/ or
#         resources/ have an entry in changelog.md, OV_APP_PLUGIN_VERSION stays
#
#       OV_SUPPORT_ROOT: another checkout, for the tests.
#
#       ------------------------------------------------------------------------

set -euo pipefail

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="${OV_SUPPORT_ROOT:-$(dirname "$SOURCE")}"

BRANCH="${1:-}"
BASE="${2:-}"
LINE="${BRANCH#support/}"

if [[ ! "$BRANCH" =~ ^support/[0-9]+\.[0-9]+$ ]]; then
    echo "[SUPPORT] FAIL: '$BRANCH' is no support/<major>.<minor>" >&2
    exit 1
fi

failed=0

function fail() {
    echo "[SUPPORT] FAIL: $BRANCH: $*" >&2
    failed=1
}

VERSION="$(awk '/^OV_VERSION_(MAJOR|MINOR|PATCH) / { v = v s $3; s = "." }
    END { print v }' "$ROOT/makefiles/makefile_version.mk")"

[ "${VERSION%.*}" = "$LINE" ] || fail "the version is $VERSION"

OV_LTS_LINES="$ROOT/abi/lts_lines" bash "$SOURCE/lts_line.sh" "$LINE" ||
    fail "$LINE is not in abi/lts_lines"

# (a shallow clone has no tags. The .0 release itself has none yet)
if ! git -C "$ROOT" rev-parse -q --verify "refs/tags/v$LINE.0" > /dev/null; then
    git -C "$ROOT" fetch -q --depth 1 origin \
        "refs/tags/v$LINE.0:refs/tags/v$LINE.0" 2> /dev/null || true
fi
if git -C "$ROOT" rev-parse -q --verify "refs/tags/v$LINE.0" > /dev/null; then
    git -C "$ROOT" diff --quiet "v$LINE.0^{commit}" -- abi/x86_64 ||
        fail "abi/x86_64 is not the baseline of v$LINE.0 any more"
elif [ "$VERSION" != "$LINE.0" ]; then
    fail "there is no tag v$LINE.0 here to compare abi/x86_64 with"
fi

FIRST="$(awk '/^## / { if (n++) exit } n' "$ROOT/changelog.md")"
TITLE="${FIRST%%$'\n'*}"
case "$TITLE" in
    "## Unreleased" | "## Version $VERSION - "*) ;;
    *) fail "changelog.md begins with '$TITLE', neither Unreleased nor $VERSION" ;;
esac
grep -q "^- " <<< "$FIRST" || fail "changelog.md: '$TITLE' has no entry"
if [ "$TITLE" = "## Unreleased" ] || [ "$VERSION" != "$LINE.0" ]; then
    ! grep -q "^### ADDED" <<< "$FIRST" ||
        fail "changelog.md: ADDED, a patch release has no new features"
fi

if [ -n "$BASE" ]; then
    # (the clone of a job may have the last commits only)
    git -C "$ROOT" cat-file -e "$BASE^{commit}" 2> /dev/null ||
        git -C "$ROOT" fetch -q --depth 1 origin "$BASE" 2> /dev/null || true

    if ! CHANGED="$(git -C "$ROOT" diff --name-only "$BASE" HEAD 2> /dev/null)"; then
        fail "$BASE is not in this clone and cannot be fetched: the changes are not looked at"
    else
        if grep -qE "^(src|resources)/" <<< "$CHANGED" &&
            ! grep -qx "changelog.md" <<< "$CHANGED"; then
            fail "src/ or resources/ changed without an entry in changelog.md"
        fi
        PLUGIN="$(git -C "$ROOT" diff "$BASE" HEAD -- src/lib/ov_app/include/ov_app_plugin.h)"
        ! grep -qE "^[+-]#define OV_APP_PLUGIN_VERSION" <<< "$PLUGIN" ||
            fail "OV_APP_PLUGIN_VERSION changed: no plugin would be loaded"
    fi
fi

[ "$failed" -eq 0 ] || exit 1
echo "[SUPPORT] OK: $BRANCH, version $VERSION"
