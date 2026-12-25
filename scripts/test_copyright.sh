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
#       Tests the licenses of the packages: scripts/copyright.sh names each part of
#       others with its text, and scripts/package_deb.sh puts the file into each
#       package. (scripts/ci_package.sh looks for them in the installed packages.)
#
#       OV_PACKAGE_DEB      another scripts/package_deb.sh
#
#       What it writes stays in build/test_copyright.* (make clean).
#
#       ------------------------------------------------------------------------

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PACKAGE_DEB="${OV_PACKAGE_DEB:-$ROOT/scripts/package_deb.sh}"
mkdir -p "$ROOT/build"
TMP="$(mktemp -d "$ROOT/build/test_copyright.XXXXXX")"
failed=0

function fail() {
    echo "[TEST   ] FAIL: $1" >&2
    failed=1
}

# has WHAT FILE: the whole text of a file is there
function has() {
    python3 -I -c '
import sys

texts = [open(name, encoding="utf-8").read().strip() for name in sys.argv[1:]]
sys.exit(texts[1] not in texts[0])
' "$TMP/copyright" "$2" || fail "the text of $1 is missing"
}

bash "$ROOT/scripts/copyright.sh" > "$TMP/copyright" || fail "copyright.sh failed"
has "openvocs" "$ROOT/LICENSE"
for FILE in CC-BY-4.0-LICENSE simple-keyboard-3.8.0/LICENSE \
    normalize-css-8.0.1/LICENSE.md fluent-ui-system-icons/LICENSE Abel/OFL.txt \
    loading-io-2.0.3/CC0.md "minimp3/README Licence statement" \
    amr_wb/vo-amrwbenc_NOTICE "dlr-logo/README Licence statement"; do
    has "$FILE" "$ROOT/LICENSES/$FILE"
done

# each image is of a license which is named
for FILE in "$ROOT"/src/HTML/images/*.svg; do
    [ -s "$FILE.LICENSE.md" ] || fail "$FILE has no .LICENSE.md"
done
for FILE in dlr-logo speaker_3.svg; do
    grep -q "/images/$FILE" "$TMP/copyright" || fail "$FILE is not named"
done

# the same version as in the SBOM: what is there, not the name of the directory
KEYBOARD="$(sed -n 's/.*simple-keyboard v\([0-9.]*\).*/\1/p' \
    "$ROOT/src/HTML/plugin/simple-keyboard-3.8.0/index.js" | head -n 1)"
grep -qxF "simple-keyboard $KEYBOARD" "$TMP/copyright" ||
    fail "simple-keyboard $KEYBOARD is not named"

# tree NAME [WITHOUT]: the licenses of a copy of the tree, without one of them
function tree() {

    local PLUGIN=src/HTML/plugin/simple-keyboard-3.8.0
    local FILE

    mkdir -p "$TMP/$1/$PLUGIN" "$TMP/$1/LICENSES"
    cp "$ROOT/LICENSE" "$TMP/$1/"
    cp "$ROOT/$PLUGIN/index.modern.js" "$TMP/$1/$PLUGIN/"
    for FILE in "$ROOT"/LICENSES/*; do
        [ "$(basename "$FILE")" = "${2:-}" ] || cp -R "$FILE" "$TMP/$1/LICENSES/"
    done
}
function copyright_of() {
    OV_LICENSES_ROOT="$TMP/$1" bash "$ROOT/scripts/copyright.sh" \
        > "$TMP/out" 2> "$TMP/err"
}
tree same
copyright_of same || fail "copyright.sh failed for a copy"
tree more
mkdir "$TMP/more/LICENSES/another"
copyright_of more && fail "a directory of LICENSES nobody named was accepted"
grep -q "LICENSES/another" "$TMP/err" || fail "not told which directory it is"
tree less Abel
copyright_of less && fail "a license without its text was accepted"

# each .deb has the file, also a meta package. Without OV_DEB_COPYRIGHT (as the
# modules call it) none has it
mkdir -p "$TMP/bin" "$TMP/dist/usr/bin" "$TMP/debian/software" "$TMP/debian/meta" \
    "$TMP/debs"
echo program > "$TMP/dist/usr/bin/program"
printf 'Package: x-common\nVersion: 1\nArchitecture: all\n' \
    > "$TMP/debian/software/control"
printf 'Package: x\nVersion: 1\nArchitecture: all\n' > "$TMP/debian/meta/control"
printf '#!/bin/sh\nexit 0\n' > "$TMP/bin/dpkg-deb"
chmod 0755 "$TMP/bin/dpkg-deb"

# package WORK COPYRIGHT
function package() {
    PATH="$TMP/bin:$PATH" OV_GPG_KEY_ID="" OV_GPG_PRIVATE_KEY="" \
        OV_DEB_COPYRIGHT="$2" bash "$PACKAGE_DEB" "$TMP/dist" "$TMP/debian" \
        "$TMP/$1" "$TMP/debs" cat > "$TMP/log" 2>&1 ||
        { cat "$TMP/log" >&2; fail "package_deb.sh failed"; }
}
package with "$TMP/copyright"
for FILE in software/usr/share/doc/x-common meta/usr/share/doc/x; do
    cmp -s "$TMP/copyright" "$TMP/with/$FILE/copyright" ||
        fail "package_deb.sh: no $FILE/copyright"
done
package without ""
[ ! -e "$TMP/without/software/usr/share" ] ||
    fail "package_deb.sh: a file nobody asked for"

[ "$failed" -eq 0 ] || exit 1
echo "[TEST   ] PASS: the licenses of the packages"
