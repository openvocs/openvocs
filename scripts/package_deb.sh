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
#       Builds the Debian packages of a repository. Used by "make deb" here
#       (openvocs-common, one package per service, openvocs ...), and by the
#       modules (recorder, pbx ...: software, services and config).
#
#       scripts/package_deb.sh DIST RESOURCES WORK OUT FILTER...
#
#       DIST        directory with all files to be packaged
#       RESOURCES   has a directory for each package, each one with a file
#                   control is one: control, conffiles, the scripts
#                   (postinst ...), and files: the paths within DIST which are
#                   part of it. The directory software has no such list, it gets
#                   whatever is left. Any other one without it is empty (a meta
#                   or transitional package).
#       WORK        is removed, and created again
#       OUT         where the packages are put
#       FILTER      command which fills the placeholders of control
#
#       OV_DEB_LIBRARIES    replaces @OV_DEB_LIBRARIES@ of control: the packages
#                           of the libraries needed
#       OV_DEB_COPYRIGHT    file which becomes /usr/share/doc/<package>/copyright of
#                           each package
#
#       ------------------------------------------------------------------------

set -euo pipefail

if [ $# -lt 5 ]; then
    echo "usage: $0 DIST RESOURCES WORK OUT FILTER..." >&2
    exit 1
fi

DIST="$1"
RESOURCES="$2"
WORK="$3"
OUT="$4"
shift 4

rm -rf "$WORK"
mkdir -p "$WORK"
cp -a "$DIST" "$WORK/software"

# every directory with a control is a package (scripts/ ... are not)
PACKAGES=()
for CONTROL in "$RESOURCES"/*/control; do
    PACKAGES+=("$(basename "$(dirname "$CONTROL")")")
done

for PACKAGE in "${PACKAGES[@]}"; do

    [ "$PACKAGE" != software ] || continue
    mkdir "$WORK/$PACKAGE"
    [ -e "$RESOURCES/$PACKAGE/files" ] || continue

    while read -r FILE; do

        [ -n "$FILE" ] || continue

        if [ ! -e "$WORK/software/$FILE" ]; then
            echo "$RESOURCES/$PACKAGE/files: there is no $FILE" >&2
            exit 1
        fi

        PARENT="$(dirname "$FILE")"
        mkdir -p "$WORK/$PACKAGE/$PARENT"
        mv "$WORK/software/$FILE" "$WORK/$PACKAGE/$FILE"
        (cd "$WORK/software" &&
            rmdir -p --ignore-fail-on-non-empty "$PARENT")

    done < "$RESOURCES/$PACKAGE/files"
done

BUILT_DEBS=()

for PACKAGE in "${PACKAGES[@]}"; do

    DEBIAN="$WORK/$PACKAGE/DEBIAN"
    mkdir "$DEBIAN"

    DEB_LIBS_ESCAPED="${OV_DEB_LIBRARIES:-}"
    DEB_LIBS_ESCAPED="${DEB_LIBS_ESCAPED//\\/\\\\}"
    DEB_LIBS_ESCAPED="${DEB_LIBS_ESCAPED//&/\\&}"
    DEB_LIBS_ESCAPED="${DEB_LIBS_ESCAPED//|/\\|}"
    sed -e "s|@OV_DEB_LIBRARIES@|${DEB_LIBS_ESCAPED}|" \
        "$RESOURCES/$PACKAGE/control" | "$@" > "$DEBIAN/control"

    if [ -e "$RESOURCES/$PACKAGE/conffiles" ]; then
        install -m 0644 "$RESOURCES/$PACKAGE/conffiles" "$DEBIAN"
    fi

    for SCRIPT in preinst postinst prerm postrm; do
        if [ -e "$RESOURCES/$PACKAGE/$SCRIPT" ]; then
            install -m 0755 "$RESOURCES/$PACKAGE/$SCRIPT" "$DEBIAN"
        fi
    done

    NAME="$(sed -n 's/^Package: //p' "$DEBIAN/control")"
    VERSION="$(sed -n 's/^Version: //p' "$DEBIAN/control")"
    ARCH="$(sed -n 's/^Architecture: //p' "$DEBIAN/control")"

    if [ -n "${OV_DEB_COPYRIGHT:-}" ]; then
        mkdir -p "$WORK/$PACKAGE/usr/share/doc/$NAME"
        cp "$OV_DEB_COPYRIGHT" "$WORK/$PACKAGE/usr/share/doc/$NAME/copyright"
    fi

    # (whatever the umask of who builds it: written by root only)
    chmod -R u+rwX,go+rX,go-w "$WORK/$PACKAGE"

    DEB_OUT="$OUT/${NAME}_${VERSION}_${ARCH}.deb"
    dpkg-deb --build --root-owner-group "$WORK/$PACKAGE" "$DEB_OUT"
    BUILT_DEBS+=("$DEB_OUT")
done

if [ "${#BUILT_DEBS[@]}" -gt 0 ] && { [ -n "${OV_GPG_KEY_ID:-}" ] || [ -n "${OV_GPG_PRIVATE_KEY:-}" ]; }; then
    bash "$(dirname "${BASH_SOURCE[0]}")/sign_packages.sh" sign \
        --export-key "$OUT" "${BUILT_DEBS[@]}"
fi
