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
#       What the release of a package ends with, by the distribution of this
#       system: ~deb13, ~ubuntu24.04, .lp160 (see makefiles/makefile_dist.mk).
#       Nothing if there is no /etc/os-release (macOS).
#
#       scripts/dist_suffix.sh [OS_RELEASE]
#
#       ------------------------------------------------------------------------

set -eu

FILE="${1:-/etc/os-release}"
[ -r "$FILE" ] || exit 0

ID=""
VERSION_ID=""
# shellcheck disable=SC1090
. "$FILE"

[ -n "$ID" ] || exit 0

# what a version of a package may consist of
ID="${ID//[^A-Za-z0-9]/}"
VERSION_ID="${VERSION_ID//[^A-Za-z0-9.]/}"

case "$ID" in
    debian | raspbian) echo "~deb${VERSION_ID%%.*}" ;;
    opensuseleap) echo ".lp${VERSION_ID//./}" ;;
    *suse* | sles | fedora | rhel | centos | rocky | almalinux)
        echo ".$ID$VERSION_ID"
        ;;
    *) echo "~$ID$VERSION_ID" ;;
esac
