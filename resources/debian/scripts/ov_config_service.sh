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
#       /etc/openvocs/ov_cc: ov_config.sh moves it. And if ov_config.sh --check
#       tells that something is to be done: the user admin has the password of
#       the example still, or there is another DB of ov_cc, which 4.6.9 or an
#       interrupted move left.)
#
#       It never fails: a package is installed without a configuration as well.
#
#       SERVICE is cc, vocs, ice_proxy, mixer, vad, merge, interconnect, or daemon:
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
    mixer | vad | merge | interconnect | daemon) FILES="$CONFIG/config.yaml" ;;
    *)
        echo "usage: $0 cc|vocs|ice_proxy|mixer|vad|merge|interconnect|daemon" >&2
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

# Print the configuration of ov_cc: a regular file only, and dd waits for no
# writer of a FIFO which somebody put there (up to 4.5.7 openvocs could)
config_of_cc() {
    if [ -f "$CONFIG/ov_cc/config.json" ]; then
        dd if="$CONFIG/ov_cc/config.json" iflag=nonblock status=none \
            2> /dev/null || true
    fi
}

# Up to 4.5.7 the DB of ov_cc was within its configuration directory, which
# ov_cc must not write to any more: ov_config.sh moves it (it creates nothing
# else which is there)
MOVE_DB=""
CHECK=""
if [ "$SERVICE" = "cc" ] && [ -z "$MISSING" ]; then
    if config_of_cc |
        grep -Eq '"(\\?/)etc(\\?/)openvocs(\\?/)ov_cc(\\?/)?"'; then
        MOVE_DB="yes"
    else
        CHECK="yes"
    fi
fi

# Up to 4.5.7 the configuration was of openvocs: ov_config.sh makes it root's
# (each host, not only the one of ov_cc). Links are not looked at.
PROTECT=""
if [ -z "$MISSING" ] && [ -z "$MOVE_DB" ] && [ -d "$CONFIG" ] &&
    [ ! -L "$CONFIG" ] &&
    [ -n "$(find -P "$CONFIG" -mindepth 1 ! -path "$CONFIG/ov_config.sh" \
        ! -type l \( ! -user root -o -perm /022 \) -print -quit 2> /dev/null)" ]; then
    PROTECT="yes"
fi

# has_admins < JSON: is control/admins a non-empty array? Parsed by jq or
# python3 if there is one (neither is a dependency), else what it looks
# like: an "admins" with a non-empty array anywhere.
has_admins() {
    _JSON="$(cat)"
    _HAS=""
    if command -v jq > /dev/null 2>&1; then
        _HAS="$(printf '%s' "$_JSON" | jq -r '
            if (.control | type) == "object" and
                (.control.admins | type) == "array" and
                (.control.admins | length) > 0
            then "yes" else "no" end' 2> /dev/null)" || _HAS=""
    fi
    if [ -z "$_HAS" ] && command -v python3 > /dev/null 2>&1; then
        _HAS="$(printf '%s' "$_JSON" | python3 -I -c '
import json, sys
c = json.load(sys.stdin).get("control")
a = c.get("admins") if isinstance(c, dict) else None
print("yes" if isinstance(a, list) and a else "no")' 2> /dev/null)" || _HAS=""
    fi
    if [ -z "$_HAS" ]; then
        if printf '%s' "$_JSON" | tr -d ' \t\r\n' |
            grep -Eq '"admins":\[[^]]'; then
            _HAS="yes"
        fi
    fi
    [ "$_HAS" = "yes" ]
}

# Up to 4.6.3 every admin of a domain was an admin of the control. Since
# 4.6.4 only the users of control/admins are, which a configuration of 4.6.3
# or before kept by an update has not: nobody is an admin of the control
# then. Told, nothing is changed (who is admin is up to the operator).
if [ "$SERVICE" = "cc" ] && [ -z "$MISSING" ] &&
    ! config_of_cc | has_admins; then
    {
        echo ""
        echo "openvocs: WARNING: $CONFIG/ov_cc/config.json has no control/admins:"
        echo "    nobody is an admin of the control (since 4.6.4 the admins of the"
        echo "    domains are none). Add the admins to \"control\", e.g."
        echo ""
        echo "        \"admins\" : [ \"admin\" ],"
        echo ""
        echo "    and restart ov_cc:  sudo systemctl restart ov_cc"
        echo "    (see docs/configuration.md, control/admins)"
        echo ""
    } >&2
fi

[ -n "$MISSING" ] || [ -n "$MOVE_DB" ] || [ -n "$PROTECT" ] ||
    [ -n "$CHECK" ] || exit 0

if [ -n "$CHECK" ] && [ -z "$PROTECT" ]; then
    : # told below, if there is something to do
elif [ -n "$MOVE_DB" ]; then
    echo "openvocs: the DB of ov_cc is moved to /var/lib/openvocs/ov_cc/db"
elif [ -n "$PROTECT" ]; then
    echo "openvocs: the configuration at $CONFIG is made root's (of 4.5.7 it was openvocs')"
else
    echo "openvocs: there is no configuration of $SERVICE, creating the default one"
fi

# Run as root, from a directory of root (0755, see the postinst of
# openvocs-common; 1775 up to 4.5.7): only the file of the package, which root
# owns and nobody else may change or replace.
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

# (3: there is something to do. One of a former version, kept by the operator,
# does not know --check, and ends with 1)
if [ -n "$CHECK" ] && [ -z "$PROTECT" ]; then
    RESULT=0
    bash "$SCRIPT" --check > /dev/null 2>&1 || RESULT=$?
    [ "$RESULT" = 3 ] || exit 0
    echo "openvocs: the DB of ov_cc has to be looked after, see below"
fi

if ! bash "$SCRIPT" --service "$SERVICE"; then
    echo "" >&2
    echo "openvocs: the configuration of $SERVICE was not created. Create it by hand:" >&2
    echo "    sudo $CONFIG/ov_config.sh <name of this server>" >&2
    echo "(see docs/configuration.md of openvocs)" >&2
fi

exit 0
