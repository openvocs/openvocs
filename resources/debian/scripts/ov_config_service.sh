#!/bin/sh
#
#       Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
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
#       This file is part of the openvocs project. http://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       ov_config_service.sh SERVICE
#
#       Run by the package of a service (postinst, %post) when it is installed
#       or updated. If the configuration of SERVICE exists, it is left as it
#       is. Otherwise ov_config.sh --service SERVICE creates the default one,
#       which creates missing files only. (For cc it runs as well if the
#       configuration names the DB of 4.5.7 and before, within
#       /etc/openvocs/ov_cc: ov_config.sh moves it.)
#
#       It never fails: a package is installed without a configuration as well.
#
#       SERVICE is cc, vocs, ice_proxy, mixer, vad, interconnect, or daemon:
#       any daemon of ov_cc which reads /etc/openvocs/config.yaml (the
#       packages of modules), the same as mixer.
#
#       OV_CONFIG_SKIP=1    create nothing, e.g. when an image is built: it
#                           would contain the keys and passwords of this run
#
#       Nothing which is there is changed, its owner neither: ov_config.sh
#       --service gives the owner openvocs only to what it created.
#
#       ------------------------------------------------------------------------

set -e

SERVICE="${1:-}"
CONFIG="/etc/openvocs"

if [ "${OV_CONFIG_SKIP:-}" = "1" ]; then
    echo "openvocs: OV_CONFIG_SKIP=1, no configuration of $SERVICE is created"
    exit 0
fi

# The files which tell that SERVICE is configured, a directory needs one file
# of its kind. The daemons share config.yaml: the second package of them finds
# it. ov_cc_vocs and the ICE proxy need a certificate of this host.
case "$SERVICE" in
    cc) FILES="$CONFIG/ov_cc/config.json" ;;
    vocs) FILES="$CONFIG/config.yaml $CONFIG/ov_cc_vocs/domains/*.json $CONFIG/certificate/*.crt" ;;
    ice_proxy) FILES="$CONFIG/config.yaml $CONFIG/certificate/*.crt" ;;
    mixer | vad | interconnect | daemon) FILES="$CONFIG/config.yaml" ;;
    *)
        echo "usage: $0 cc|vocs|ice_proxy|mixer|vad|interconnect|daemon" >&2
        exit 0
        ;;
esac

# (a pattern which matches nothing stays as it is, and is missing)
MISSING=""
for FILE in $FILES; do
    if [ ! -e "$FILE" ]; then
        MISSING="yes"
    fi
done

# Up to 4.5.7 the DB of ov_cc was within its configuration directory, which
# ov_cc must not write to any more: ov_config.sh moves it (it creates nothing
# else which is there)
MOVE_DB=""
if [ "$SERVICE" = "cc" ] && [ -z "$MISSING" ] &&
    grep -Eq '"(\\?/)etc(\\?/)openvocs(\\?/)ov_cc(\\?/)?"' \
        "$CONFIG/ov_cc/config.json" 2> /dev/null; then
    MOVE_DB="yes"
fi

[ -n "$MISSING" ] || [ -n "$MOVE_DB" ] || exit 0

if [ -n "$MOVE_DB" ]; then
    echo "openvocs: the DB of ov_cc is moved to /var/lib/openvocs/ov_cc/db"
else
    echo "openvocs: there is no configuration of $SERVICE, creating the default one"
fi

# Run as root, from a directory the group openvocs writes to (1775, see the
# postinst of openvocs-common): only the file of the package, which root owns
# and nobody else may change (the sticky bit keeps others from replacing it).
SCRIPT="$CONFIG/ov_config.sh"
if [ -L "$CONFIG" ] || [ ! -d "$CONFIG" ] ||
    [ "$(stat -c %u -- "$CONFIG")" != 0 ] ||
    [ -L "$SCRIPT" ] || [ ! -f "$SCRIPT" ] ||
    [ "$(stat -c %u -- "$SCRIPT")" != 0 ] ||
    [ -n "$(find "$SCRIPT" -maxdepth 0 -perm /022)" ] ||
    { [ -n "$(find "$CONFIG" -maxdepth 0 -perm /022)" ] &&
        [ -z "$(find "$CONFIG" -maxdepth 0 -perm -1000)" ]; }; then
    echo "openvocs: $SCRIPT is not run: it has to be a file (no link) of root" \
        "which only root may change, within a directory of root" >&2
    echo "    ls -ld $CONFIG $SCRIPT" >&2
    echo "Reinstall openvocs-common, or create the configuration by hand (see" \
        "docs/configuration.md of openvocs)" >&2
    exit 0
fi

if ! bash "$SCRIPT" --service "$SERVICE"; then
    echo "" >&2
    echo "openvocs: the configuration of $SERVICE was not created. Create it by hand:" >&2
    echo "    sudo $CONFIG/ov_config.sh <name of this server>" >&2
    echo "(see docs/configuration.md of openvocs)" >&2
fi

exit 0
