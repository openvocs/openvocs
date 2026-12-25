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
#       Writes the copyright file of the packages: LICENSE, and the licenses of what
#       is part of the packages and not of openvocs, with their texts of LICENSES/.
#
#       scripts/copyright.sh > copyright
#
#       One file, as this is the only one each installation keeps: Debian asks for
#       /usr/share/doc/<package>/copyright, and the images for containers leave
#       out whatever else is there.
#
#       A directory of LICENSES/ which is neither listed here nor named as one which
#       concerns no package fails: whoever adds one decides it.
#
#       OV_LICENSES_ROOT    another tree, for the tests
#
#       ------------------------------------------------------------------------

set -euo pipefail

ROOT="${OV_LICENSES_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
KEYBOARD="$ROOT/src/HTML/plugin/simple-keyboard-3.8.0/index.modern.js"

# Of the development, or of libraries of the distribution, which are linked but in no
# package of openvocs: they have their own copyright file. (The Apache License itself
# is LICENSE)
NOT_SHIPPED=" APACHE-LICENSE-2.0.txt APACHE_copyright_statements opus systemd "

SHIPPED=" "
RULE="------------------------------------------------------------------------------"

# part DIRECTORY FILE WHAT WHERE LICENSE
function part() {
    if [ ! -s "$ROOT/LICENSES/$1${2:+/$2}" ]; then
        echo "$0: there is no LICENSES/$1${2:+/$2}" >&2
        exit 1
    fi
    SHIPPED="$SHIPPED$1 "
    printf '%s\n%s\nFiles: %s\nLicense: %s\n\n' "$RULE" "$3" "$4" "$5"
    cat "$ROOT/LICENSES/$1${2:+/$2}"
    printf '\n\n'
}

# (the directory has the name of the version it was made for, not of the one there)
VERSION="$(sed -n 's/.*simple-keyboard v\([0-9.]*\).*/\1/p' "$KEYBOARD" | head -n 1)"
if [ -z "$VERSION" ]; then
    echo "$0: no version of simple-keyboard in $KEYBOARD" >&2
    exit 1
fi

cat << 'EOF_TEXT'
OPENVOCS community
Source: https://openvocs.org

Copyright (c) German Aerospace Center DLR e.V. (GSOC)
Copyright (c) Spacecomms GmbH

OPENVOCS is licensed under the Apache License, Version 2.0, the first text below. What
is part of the packages and was made by others follows, each one with its license.
The files are those of the packages openvocs-common (libraries), openvocs-vocs
(/srv/openvocs/HTML) and openvocs-cc (/srv/openvocs/ov_cc).

EOF_TEXT
cat "$ROOT/LICENSE"
printf '\n\n'

part CC-BY-4.0-LICENSE "" "Logo and icons of OPENVOCS" \
    "openvocs_logo*.svg and ov_icons.svg in /srv/openvocs" "CC-BY-4.0"
part dlr-logo "README Licence statement" "Logo of DLR" \
    "/srv/openvocs/HTML/images/dlr-logo*.svg" "of DLR, the text below"
part simple-keyboard-3.8.0 LICENSE "simple-keyboard $VERSION" \
    "/srv/openvocs/HTML/plugin/simple-keyboard-3.8.0" MIT
part normalize-css-8.0.1 LICENSE.md "normalize.css 8.0.1" \
    "/srv/openvocs/HTML/css/third-party/normalize.css" MIT
part fluent-ui-system-icons LICENSE "Fluent UI System Icons" \
    "/srv/openvocs/HTML/fonts/fluentui-system-icons, and changed (a third wave)
       /srv/openvocs/HTML/images/speaker_3.svg" MIT
part Abel OFL.txt "Abel" \
    "/srv/openvocs/HTML/fonts/abel, /srv/openvocs/ov_cc/Abel-Regular.ttf" "OFL-1.1-RFN"
part loading-io-2.0.3 CC0.md "loading.io css-spinner 2.0.3" \
    "/srv/openvocs/HTML/css/third-party/loading_io.css" "CC0-1.0"
part minimp3 "README Licence statement" "minimp3, values of tables" \
    "/usr/lib/libov_mp3*" "CC0-1.0, the text above"
part amr_wb "README Licence statement" "opencore-amr and vo-amrwbenc, values of tables" \
    "/usr/lib/libov_amr_wb*" "Apache-2.0, the first text"
part amr_wb vo-amrwbenc_NOTICE "vo-amrwbenc, its NOTICE" "/usr/lib/libov_amr_wb*" \
    "Apache-2.0"

for FILE in "$ROOT"/LICENSES/*; do
    NAME="$(basename "$FILE")"
    if [[ "$SHIPPED$NOT_SHIPPED" != *" $NAME "* ]]; then
        echo "$0: LICENSES/$NAME: is it of something the packages have?" >&2
        exit 1
    fi
done
