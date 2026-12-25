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
#
#       Tests the versions of the packages: the release with the distribution
#       (dist_suffix.sh, makefile_dist.mk), and which versions of community the
#       packages of a module accept (makefile_module_version.mk, lts_line.sh).
#
#       ------------------------------------------------------------------------

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf -- "${TMP:?}"' EXIT
failed=0

function is() {
    if [ "$2" != "$3" ]; then
        echo "[TEST   ] FAIL: $1: '$2', not '$3'" >&2
        failed=1
    fi
}

# suffix ID VERSION_ID
function suffix() {
    printf 'NAME="x y"\nID="%s"\nVERSION_ID="%s"\n' "$1" "$2" > "$TMP/os-release"
    bash "$ROOT/scripts/dist_suffix.sh" "$TMP/os-release"
}

is "Debian 13" "$(suffix debian 13)" "~deb13"
is "Raspberry Pi OS" "$(suffix raspbian 12)" "~deb12"
is "Ubuntu 24.04" "$(suffix ubuntu 24.04)" "~ubuntu24.04"
is "Leap 16.0" "$(suffix opensuse-leap 16.0)" ".lp160"
is "Tumbleweed" "$(suffix opensuse-tumbleweed 20261220)" ".opensusetumbleweed20261220"
is "no version" "$(suffix arch '')" "~arch"
is "no os-release" "$(bash "$ROOT/scripts/dist_suffix.sh" "$TMP/none")" ""

# release BUILD_ID SUFFIX
cat > "$TMP/dist.mk" << 'EOF_MK'
include $(OPENVOCS_ROOT)/makefiles/makefile_dist.mk
$(info $(OV_PACKAGE_RELEASE))
all: ;
EOF_MK
function release() {
    env -u MAKEFLAGS -u MAKELEVEL make -s -f "$TMP/dist.mk" OPENVOCS_ROOT="$ROOT" \
        OV_VERSION_BUILD_ID="$1" OV_DIST_SUFFIX="$2"
}
is "release" "$(release 812 '~deb13')" "812~deb13"
is "release of a first build" "$(release 0 '~deb13')" "1~deb13"
is "release without a suffix" "$(release 7 '')" "7"

# next MINOR PATCH: the versions of community a module built with it accepts
mkdir -p "$TMP/c/makefiles" "$TMP/c/scripts" "$TMP/c/abi"
cp "$ROOT/makefiles/makefile_module_version.mk" "$TMP/c/makefiles/"
cp "$ROOT/scripts/lts_line.sh" "$TMP/c/scripts/"
printf '# lines\n4.8\n' > "$TMP/c/abi/lts_lines"
cat > "$TMP/module.mk" << 'EOF_MK'
OV_X_VERSION_MAJOR := 1
OV_X_VERSION_MINOR := 0
OV_X_VERSION_PATCH := 0
OV_VER_PREFIX := OV_X
include $(OPENVOCS_ROOT)/makefiles/makefile_module_version.mk
$(info $(OV_X_COMMUNITY) $(OV_X_COMMUNITY_NEXT))
all: ;
EOF_MK
function next() {
    printf 'OV_VERSION_MAJOR := 4\nOV_VERSION_MINOR := %s\nOV_VERSION_PATCH := %s\n' \
        "$1" "$2" > "$TMP/c/makefiles/makefile_version.mk"
    env -u MAKEFLAGS -u MAKELEVEL make -s -f "$TMP/module.mk" \
        OPENVOCS_ROOT="$TMP/c"
}
# (the whole line, whatever patch it was built with)
is "module, LTS line" "$(next 8 0)" "4.8.0 4.9"
is "module, patch of an LTS line" "$(next 8 3)" "4.8.0 4.9"
is "module, line after an LTS line" "$(next 9 0)" "4.9.0 4.9.1"
is "module, other line" "$(next 6 11)" "4.6.11 4.6.12"
rm "$TMP/c/abi/lts_lines"
is "module, no list of lines" "$(next 8 3)" "4.8.3 4.8.4"

# older OLDER NEWER, as the package manager has it
function older() {
    if ! dpkg --compare-versions "$1" lt "$2"; then
        echo "[TEST   ] FAIL: $1 is not older than $2" >&2
        failed=1
    fi
}
if command -v dpkg > /dev/null 2>&1; then
    older 4.6.11-900 4.7.0-5~deb13
    older 4.7.0-5~deb13 4.7.0-5~deb14
    older 4.7.0-5~ubuntu24.04 4.7.0-5~ubuntu26.04
    older 4.7.0-5~deb13 4.7.1-1~deb13
    # what a module of an LTS line requires: >= 4.8.0, << 4.9
    older 4.7.9-900~deb13 4.8.0
    older 4.8.0 "4.8.0-$(release 0 '~deb13')"
    older 4.8.0 4.8.3-812~ubuntu24.04
    older 4.8.12-1~deb13 4.9
    older 4.9 4.9.0~rc1-1~deb13
    older 4.9 4.9.0-1~deb13
fi

# the same as rpm has it: a requirement has no release, only the version counts
if command -v rpm > /dev/null 2>&1 &&
    [ "$(rpm --eval '%{lua:print(rpm.vercmp("1.0", "1.1"))}' 2> /dev/null)" = -1 ]; then
    for PAIR in "4.7.9 4.8.0" "4.8.12 4.9" "4.9 4.9.0" "4.9 4.9.0~rc1" \
        "812.lp160 812.lp161"; do
        is "rpm: $PAIR" "$(rpm --eval "%{lua:print(rpm.vercmp(\"${PAIR% *}\", \"${PAIR#* }\"))}")" "-1"
    done
fi

[ "$failed" -eq 0 ] || exit 1
echo "[TEST   ] PASS: versions of the packages, and what modules require"
