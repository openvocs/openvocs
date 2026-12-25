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
#       Builds a former release from its commit, for the tests of updates
#       (ci_update_test.sh) and of services of different releases (ci.sh mixed).
#
#       scripts/ci_former_release.sh VERSION [packages]
#
#       To build/former/VERSION: build/bin, build/lib ... or with "packages"
#       packages/*.deb or *.rpm. The last line of the output is this directory.
#       What is there of the same commit is used as it is (the CI caches it).
#
#       The commits are in scripts/ci_former_releases.txt. One which is not in this
#       clone (a CI checkout is a shallow one) is fetched from origin. Where
#       there is no git (scripts/ci_docker.sh) OV_FORMER_SOURCES names a directory
#       with VERSION.tar of each one (git archive).
#
#       CI_JOBS         processes used to build (default 4)
#
#       ------------------------------------------------------------------------

set -eu

cd "$(dirname "${BASH_SOURCE[0]}")/.."
ROOT="$PWD"

VERSION="${1:-}"
WHAT="${2:-build}"

COMMIT="$(awk -v v="$VERSION" '$1 == v { print $2 }' \
    scripts/ci_former_releases.txt)"
if [ -z "$COMMIT" ]; then
    echo "$0: $VERSION is not in scripts/ci_former_releases.txt" >&2
    exit 1
fi

TREE="$ROOT/build/former/$VERSION"

if [ "$(cat "$TREE/.done.$WHAT" 2> /dev/null)" = "$COMMIT" ]; then
    echo "$TREE"
    exit 0
fi

if [ ! -e "$TREE/.sources" ]; then

    mkdir -p "$TREE"
    if [ -n "${OV_FORMER_SOURCES:-}" ]; then
        tar -C "$TREE" -xf "$OV_FORMER_SOURCES/$VERSION.tar"
    else
        git cat-file -e "$COMMIT^{commit}" 2> /dev/null ||
            git fetch -q --depth 1 origin "$COMMIT"
        git archive "$COMMIT" | tar -C "$TREE" -xf -
    fi
    chmod -R go-w "$TREE"
    touch "$TREE/.sources"
fi

LOG="$ROOT/build/former/$VERSION.log"
echo "[CI     ] building $VERSION ($WHAT), see build/former/$VERSION.log" >&2

(
    cd "$TREE"
    # (of this release, not of the one env.sh was sourced for)
    unset OPENVOCS_ROOT OPENVOCS_LIBS LD_LIBRARY_PATH OV_SANITIZE OV_COVERAGE
    # nothing of a former one is signed, the version is told from no git
    unset OV_GPG_KEY_ID OV_GPG_PRIVATE_KEY OV_GPG_PASSPHRASE
    export GIT_CEILING_DIRECTORIES="$ROOT/build"
    # shellcheck disable=SC1091
    source ./env.sh > /dev/null

    # a newer compiler has more warnings: they are not of interest here
    OPTIONS=(OV_VERSION_BUILD_ID=1 OV_WERROR=0)
    if [ "$WHAT" = packages ]; then
        OPTIONS+=(OV_BUILD_MODE=STRIP)
        make -j "${CI_JOBS:-4}" build "${OPTIONS[@]}"
        mkdir -p packages
        if command -v dpkg-deb > /dev/null 2>&1; then
            make deb "${OPTIONS[@]}"
            mv build/*.deb packages/
        else
            make rpm "${OPTIONS[@]}"
            mv build/*.rpm packages/
        fi
    else
        make -j "${CI_JOBS:-4}" build "${OPTIONS[@]}"
    fi
) > "$LOG" 2>&1 || {
    grep -E -m5 -A5 "error:|Error " "$LOG" >&2 || true
    tail -n 20 "$LOG" >&2
    echo "[CI     ] $VERSION CANNOT BE BUILT HERE" >&2
    exit 1
}

echo "$COMMIT" > "$TREE/.done.$WHAT"
echo "$TREE"
