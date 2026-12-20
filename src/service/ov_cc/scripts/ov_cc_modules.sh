#!/bin/sh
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
#       Write modules/modules.json of the web page of ov_cc: the modules which
#       are there. To be called by each package with a module once it was
#       installed or removed, see MODULES.md.
#
#       Usage: ov_cc_modules.sh [directory of the page]
#
#       ------------------------------------------------------------------------
set -e

# a-z has no capital letters, whatever the language is
LC_ALL=C
export LC_ALL

HTML="${1:-/srv/openvocs/ov_cc}"

# nothing to list, e.g. the page or all modules were removed
[ -d "$HTML/modules" ] || exit 0

LIST=""

for file in "$HTML"/modules/*/module.js; do

    [ -f "$file" ] || continue
    id=$(basename "$(dirname "$file")")

    # what ov_cc_modules.js accepts
    case "$id" in
    *[!a-z0-9_-]*)
        echo "ov_cc_modules: $id is left out, a name may have a-z, 0-9, _ and - only" >&2
        continue
        ;;
    esac

    LIST="$LIST${LIST:+, }\"$id\""
done

if [ -z "$LIST" ]; then
    rm -f "$HTML/modules/modules.json"
    rmdir "$HTML/modules" 2>/dev/null || true
    exit 0
fi

# never half of it, for whoever loads the page right now
TMP=$(mktemp "$HTML/modules/.modules.json.XXXXXX")
trap 'rm -f "$TMP"' EXIT INT TERM
printf '[%s]\n' "$LIST" > "$TMP"
chmod 0644 "$TMP"
mv "$TMP" "$HTML/modules/modules.json"
trap - EXIT INT TERM
