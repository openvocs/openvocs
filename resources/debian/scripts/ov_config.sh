#!/usr/bin/env bash
#
#       Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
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
#       Authors         Markus Toepfer, Michael Beer
#
#       ------------------------------------------------------------------------

set -euo pipefail

function usage() {

    cat <<EOF
usage: ov_config.sh <name of this server>
       ov_config.sh --service <cc|vocs|ice_proxy|mixer|vad|interconnect|daemon>
                    [name]

Creates the configuration, certificates and passwords of openvocs on this host.
To be run as root. If it runs again with the same parameters, each file stays as
it is.

--service creates only what this service needs, and only the files which are
missing: an existing file is never replaced. The packages of the services run
it. The name is the one of the last run, or the one of this host. daemon is
any daemon of ov_cc which reads config.yaml (as mixer). Only what it created
gets the owner openvocs (in /etc/openvocs root and the group openvocs). A new
password of the user admin is written to /var/lib/openvocs-config/admin_password
(root only), not shown.

    OV_STUN_HOST, OV_STUN_PORT  STUN server of the ICE proxy, needed behind NAT
    OV_KEY_TYPE                 key of a new certificate: rsa (default), ecdsa or
                                mldsa65
    SETUP_RECORDER=yes          create the configuration of ov_recorder (package
                                openvocs-recorder), and load its plugin at
                                ov_cc_vocs
EOF
}

case "${1:-}" in
    -h | --help)
        usage
        exit 0
        ;;
esac

function validate_host_or_ip() {
    local value="$1"
    local label="$2"
    # (no option: --help was the name of a server)
    if [[ ! "$value" =~ ^[A-Za-z0-9:][A-Za-z0-9._:-]*$ ]] || [[ "$value" == *".."* ]]; then
        echo "Invalid $label: '$value' (expected hostname or IP address)" >&2
        exit 1
    fi
}

function is_ip_address() {
    local value="$1"
    if [[ "$value" =~ ^([0-9]{1,3}\.){3}[0-9]{1,3}$ ]]; then
        return 0
    fi
    if [[ "$value" == *:* ]] && [[ "$value" =~ ^[0-9A-Fa-f:]+$ ]]; then
        return 0
    fi
    return 1
}

#-------------------------------------------------------------------------------

# Root runs this script in directories the services own: a service taken over
# may replace any file or directory there by a link at any time, to make root
# write or change a file elsewhere. Guarded against that:
#
# - in_dir runs a command within a directory of openvocs itself: it changes to
#   it, and refuses it unless its real path is the expected one (a directory
#   replaced by a link to elsewhere). The command names files by their name
#   only, so no directory of the path is looked up again.
# - put_file creates a new file (O_EXCL, which never follows a link) with its
#   mode from umask, and renames it to FILE: a link there is replaced. No file
#   is written or chmoded by its path.
# - read_file does not follow a link.
# - fix_ownership: chown -R does not follow links, chmod runs as openvocs.
#
# Not guarded: mkdir -p (it may create an empty directory elsewhere), and the
# moves of the files of 4.0.3 (move_former_files, rename_former_config).

# The real path DIR has to have: the one of its top directory of openvocs
# (which the services cannot replace, /etc, /var/lib and /var/log belong to
# root) and the rest of DIR.
function real_dir() {

    local TOP REAL

    for TOP in "$DIR_CONFIG" "$DIR_STATE" "$DIR_LOG" "$DIR_INITIAL"; do
        case "$1" in
            "$TOP" | "$TOP"/*)
                REAL="$(realpath -m -- "$TOP")"
                echo "$REAL${1#"$TOP"}"
                return 0
                ;;
        esac
    done

    # (one of root, e.g. /var/lib)
    echo "$1"
}

# in_dir DIR COMMAND...: run COMMAND within DIR, see above
function in_dir() {

    local DIR="$1"
    local REAL
    shift

    REAL="$(real_dir "$DIR")"
    (
        cd -P -- "$DIR"
        if [[ "$(pwd -P)" != "$REAL" ]]; then
            echo "$DIR is not $REAL (a link?), it is left as it is" >&2
            exit 1
        fi
        "$@"
    )
}

# Write SOURCE to FILE, readable as MODE says, see above. A file which is
# there is replaced.
function put_file() {

    local SOURCE="$1"
    local FILE="$2"
    local MODE="$3"
    local TMP=".ov_config.$$.$RANDOM$RANDOM"

    # (umask in the subshell of in_dir only)
    in_dir "$(dirname "$FILE")" bash -c '
        umask "$(printf "%04o" $(( 0777 & ~$3 )))" &&
        dd if="$1" of="$2" conv=excl status=none &&
        mv -f -T -- "$2" "$4"' put_file "$SOURCE" "$TMP" "$MODE" \
        "$(basename "$FILE")"
}

# Print FILE, a regular file, not a link
function read_file() {
    in_dir "$(dirname "$1")" dd if="$(basename "$1")" iflag=nofollow \
        status=none
}

# Install the file created by this script from NEW. If it ran with the same
# parameters before, the file stays as it is, with whatever was changed. Otherwise
# it is replaced, and a file which differs is kept as a backup. INITIAL is what
# the script created last.
# Files are readable by their owner only, some hold passwords.
function replace_file() {

    local NEW="$1"
    local FILE="$2"
    local INITIAL="$3"

    # --service: what is there is kept, whatever it is
    if [[ -n "$SERVICE" ]] && [ -e "$FILE" ]; then
        return
    fi

    if [ -s "$FILE" ] && [[ -n "$SAME_PARAMETERS" ]]; then

        # another version of this script
        if ! cmp -s "$NEW" "$INITIAL" && ! cmp -s "$NEW" "$FILE"; then
            put_file "$NEW" "$INITIAL" 0600
            KEPT+=("$FILE, new: $INITIAL")
        fi

        return
    fi

    if [ -s "$FILE" ] && ! cmp -s "$NEW" "$FILE"; then
        back_up "$FILE"
    fi

    put_file "$NEW" "$FILE" 0600
    put_file "$NEW" "$INITIAL" 0600
}

# Not next to the file: ov_io reads each file of a directory with domains
function back_up() {

    local BACKUP
    BACKUP="$DIR_INITIAL/backup/${1//\//_}.$(date +%Y%m%d%H%M%S)"
    ( umask 077; mkdir -p "$DIR_INITIAL/backup" )
    in_dir "$(dirname "$1")" mv -T -- "$(basename "$1")" "$BACKUP"
    BACKUPS+=("$BACKUP")
}

# Install stdin as config file $1, see replace_file
function install_config() {

    local INITIAL="$DIR_INITIAL/${1//\//_}"

    ( umask 077; mkdir -p "$DIR_INITIAL" )
    cat > "$WORK/new"
    replace_file "$WORK/new" "$1" "$INITIAL"
}

#-------------------------------------------------------------------------------

# The config of ov_recorder: how to connect to ov_cc, and to the plugin of
# ov_cc_vocs. Each recorder of this host uses it, see the README of the
# repository recorder.
function generate_config_recorder() {

    mkdir -p "$DIR_RECORDER"
    install_config "$DIR_RECORDER/config.json" <<EOF
{
  "log" : {
    "systemd" : true,
    "file" : "stdout",
    "level" : "info"
  },
  "control" :
  {
    "socket" :
    {
      "host" : "$CONTROL_HOST",
      "port" : $CONTROL_PORT,
      "type" : "TLS"
    },
    "certificate" :
    {
      "certificate" : "$DIR_SERVICES/services.crt",
      "key" : "$DIR_SERVICES/services.key",
      "ca" :
      {
        "file" : "$DIR_SERVICES/control.crt"
      }
    },
    "login" :
    {
      "user" : "$SERVICES_USER",
      "path" : "$SERVICES_PASSWORD_FILE"
    }
  },
  "recorder" :
  {
    "manager" :
    {
      "host" : "$RECORDER_HOST",
      "port" : $RECORDER_PORT,
      "type" : "TCP"
    },
    "login" :
    {
      "path" : "$PASSWORD_FILE"
    },
    "worm" :
    {
      "path" : "$DIR_STATE/recordings",
      "key" : "$DIR_STATE/recorder/recordings.key",
      "immutable" : true,
      "encrypt" : true
    }
  }
}
EOF

}

# What was created belongs to the services, also if something failed in between
function clean_up() {

    local STATUS=$?

    # (fix_ownership needs WORK, see fix_ownership_service)
    if [[ -n "$WORK" ]]; then
        fix_ownership || true
        rm -rf "$WORK"
    fi

    exit "$STATUS"
}

# The name of the last run (the other services have it already), or the one of
# this host
function service_name() {

    local NAME=""

    NAME="$(sed -n 's/^name=//p' /var/lib/openvocs/ov_config/parameters \
        2> /dev/null || true)"

    if [[ -z "$NAME" ]]; then
        NAME="$(hostname -f 2> /dev/null || true)"
    fi
    if [[ -z "$NAME" ]] || [[ "$NAME" == "localhost" ]] ||
        [[ ! "$NAME" =~ ^[A-Za-z0-9:][A-Za-z0-9._:-]*$ ]]; then
        NAME="$(uname -n)"
    fi

    echo "$NAME"
}

WORK=""

if [ "$EUID" -ne 0 ]; then
    echo "Please run as root" >&2
    exit 1
fi

# --service SERVICE [name]: what the package of SERVICE needs, see usage
SERVICE=""
if [[ "${1:-}" == "--service" ]]; then
    SERVICE="${2:-}"
    case "$SERVICE" in
        cc | vocs | ice_proxy | mixer | vad | interconnect | daemon) ;;
        *)
            echo "Unknown service: '$SERVICE'" >&2
            usage >&2
            exit 1
            ;;
    esac
    shift 2
    if [[ -z "${1:-}" ]]; then
        set -- "$(service_name)"
    fi
fi

if [[ -z "${1:-}" ]]; then
    echo "You need to provide some IP/HOST to generate the config." >&2
    usage >&2
    exit 1
fi

validate_host_or_ip "$1" "IP/HOST"

# The host of Asterisk of former versions: the SIP gateway and the PBX get their
# configuration from ov_cc now
if [[ $# -gt 1 ]]; then
    echo "Only the name of this server is needed: the SIP gateway and the PBX" >&2
    echo "are configured at ov_cc." >&2
    usage >&2
    exit 1
fi

# "yes" or empty, whatever it was set to
if [[ -n "${SETUP_RECORDER:-}" ]]; then
    SETUP_RECORDER="yes"
else
    SETUP_RECORDER=""
fi

# before anything is changed
case "${OV_KEY_TYPE:-rsa}" in
    rsa | ecdsa | mldsa65) ;;
    *)
        echo "Unsupported OV_KEY_TYPE=$OV_KEY_TYPE (expected rsa, ecdsa, or mldsa65)" >&2
        exit 1
        ;;
esac

CWD="$PWD"
IP="$1"

DIR_HTML="/srv/openvocs/HTML"
DIR_HTML_OV_CC="/srv/openvocs/ov_cc"
DIR_CONFIG="/etc/openvocs"
DIR_STATE="/var/lib/openvocs"
DIR_STATE_OV_CC="$DIR_STATE/ov_cc"
DIR_LOG="/var/log/openvocs"

DIR_OV_CC="$DIR_CONFIG/ov_cc"
# The DB of ov_cc (users, roles, loops, password hashes), which it changes: not
# within its configuration, which it must not be able to change. Up to 4.5.7 it
# was DIR_OV_CC, see move_db_of_ov_cc.
DIR_DB_OV_CC="$DIR_STATE_OV_CC/db"
# shared by the services which are daemons of ov_cc
CONFIG_SERVICES="$DIR_CONFIG/config.yaml"
DIR_VOCS="$DIR_CONFIG/ov_cc_vocs"
# The copy ov_cc_vocs has of the users, roles and loops of ov_cc, and what the
# users set (volumes ...)
DIR_STATE_VOCS="$DIR_STATE/ov_cc_vocs"
# The certificate of the web servers
DIR_CERTIFICATE="$DIR_CONFIG/certificate"
DIR_SERVICES="$DIR_CONFIG/services"
DIR_RECORDER="$DIR_CONFIG/recorder"

DIR_DOMAINS="$DIR_VOCS/domains"

# of the mixers, the VAD, the ICE proxy and the recorders at ov_cc_vocs
PASSWORD_FILE="$DIR_SERVICES/password_media"

# All of this was here, up to version 4.0.3, see move_former_files
DIR_FORMER="$DIR_CONFIG/ov_mc_vocs"

# The services of this host at ov_cc: their name, their user in the DB of
# ov_cc (it is no admin)
SERVICES_NAME="$(uname -n)"
SERVICES_USER="ov_services"
SERVICES_PASSWORD_FILE="$DIR_SERVICES/password"

# The one of ov_cc_vocs: it gets the password hashes of all users, the other
# services do not need them
VOCS_USER="ov_vocs"
VOCS_PASSWORD_FILE="$DIR_SERVICES/password_vocs"

BACKUPS=()
KEPT=()

# What this script created, and what it replaced, see replace_file. Of root
# only: it has copies of the secrets, and the new password of admin.
# (not within DIR_STATE, a directory of openvocs, which could replace it: up to
# 4.5.7 it was DIR_STATE/ov_config, see move_former_initial)
DIR_INITIAL="/var/lib/openvocs-config"
ADMIN_PASSWORD_FILE="$DIR_INITIAL/admin_password"

CERTIFICATE_KEPT=""

# Password of the user admin, if it was set by this script
ADMIN_PASSWORD=""
ADMIN_PASSWORD_KEPT=""

# The example DB of ov_cc, see install_example_db
EXAMPLE_DB="/usr/share/openvocs/ov_cc/auth"

# Password "admin" of resources/config/auth, the example DB
EXAMPLE_HASH="4Ky/Oh0Z9OSrG1vx4gZ4LVAFqhBmHoIb0h8vsxi/u/M="
EXAMPLE_SALT="hb8E2Yax40N7kjmKzseDkB16/flfYZBUT0ihBXwT5pY="

validate_host_or_ip "$SERVICES_NAME" "hostname"

# The STUN server the ICE proxy asks for its public address: none unless
# OV_STUN_HOST names one (each host configured asked a fixed, foreign one)
STUN_SERVER=""
if [ -n "${OV_STUN_HOST:-}" ]; then
    validate_host_or_ip "$OV_STUN_HOST" "OV_STUN_HOST"
    if [[ ! "${OV_STUN_PORT:-3478}" =~ ^[0-9]+$ ]]; then
        echo "Invalid OV_STUN_PORT: '${OV_STUN_PORT}'" >&2
        exit 1
    fi
    STUN_SERVER=",
    \"stun\" :
    {
     \"server\" :
     {
       \"host\" : \"$OV_STUN_HOST\",
       \"type\" : \"UDP\",
       \"port\" : ${OV_STUN_PORT:-3478}
     }
    }"
fi

###############################################################################
#                                   Sockets
###############################################################################

ICE_INTERNAL_HOST="127.0.0.1"

ICE_PROXY_HOST="$ICE_INTERNAL_HOST"
ICE_PROXY_PORT=11601

ICE_PROXY_EXTERNAL_HOST="$IP"
ICE_PROXY_EXTERNAL_PORT=30001

MIXER_HOST="$ICE_INTERNAL_HOST"
MIXER_PORT=11602

VAD_HOST="$ICE_INTERNAL_HOST"
VAD_PORT=11603

# ov_cc: the socket of the services, and the port of the web clients
CONTROL_HOST="$ICE_INTERNAL_HOST"
CONTROL_PORT=11600
OV_CC_WEB_PORT=1445

# plugin of the recorders at ov_cc_vocs, SETUP_RECORDER only
RECORDER_HOST="$ICE_INTERNAL_HOST"
RECORDER_PORT=11604

# The plugin of the recorders, loaded by ov_cc_vocs with SETUP_RECORDER
RECORDER_PLUGIN=""
if [[ -n "$SETUP_RECORDER" ]]; then
    RECORDER_PLUGIN=",
      \"plugins\" :
      {
        \"load\" :
        {
          \"ov_recorder_plugin\" :
          {
            \"socket\" :
            {
              \"manager\" :
              {
                \"host\" : \"$RECORDER_HOST\",
                \"port\" : $RECORDER_PORT,
                \"type\" : \"TCP\"
              }
            },
            \"password\" :
            {
              \"path\" : \"$PASSWORD_FILE\"
            },
            \"db\" :
            {
              \"type\" : \"sqlite\",
              \"db\" : \"$DIR_STATE/recordings.sqlite\"
            }
          }
        }
      }"
fi

#-------------------------------------------------------------------------------

# Up to version 4.0.3 the config of the services was JSON, config.json. With
# changes of the operator it is kept as it is (JSON is YAML as well), otherwise it
# is created again.
function rename_former_config() {

    local FORMER="$DIR_CONFIG/config.json"
    local FORMER_INITIAL="$DIR_INITIAL/${FORMER//\//_}"
    local INITIAL="$DIR_INITIAL/${CONFIG_SERVICES//\//_}"

    # (the package of the services may have renamed it already)
    if [ -e "$FORMER" ] && [ ! -e "$CONFIG_SERVICES" ]; then
        mv "$FORMER" "$CONFIG_SERVICES"
    fi

    [ -f "$FORMER_INITIAL" ] || return 0

    if cmp -s "$FORMER_INITIAL" "$CONFIG_SERVICES"; then
        rm -f "$FORMER_INITIAL" "$CONFIG_SERVICES"
    else
        mv -f "$FORMER_INITIAL" "$INITIAL"
    fi
}

# Up to version 4.0.3 the DB, the domains, the certificate and the password of
# ov_cc_vocs were in one directory, with the name of a former service: move them,
# and change each configuration which names them. Nothing is lost, what nobody
# needs any more is kept with the backups.
function move_former_files() {

    [ -d "$DIR_FORMER" ] || return 0

    local SERVICE FILE NAME
    local BACKUP="$DIR_INITIAL/backup"

    # they have the DB and the configurations in memory, and would write them back
    if command -v systemctl > /dev/null 2>&1; then
        for SERVICE in ov_cc ov_cc_vocs; do
            if systemctl is-active --quiet "$SERVICE.service"; then
                echo "The files of $DIR_FORMER have to be moved: stop the services" >&2
                echo "(systemctl stop openvocs.target), and run this again." >&2
                exit 1
            fi
        done
    fi

    ( umask 077; mkdir -p "$BACKUP" "$DIR_STATE_VOCS" )
    mkdir -p "$DIR_CERTIFICATE" "$DIR_SERVICES" "$DIR_DOMAINS"

    # First the configurations. (they may have \/ instead of /)
    local S='\\?/'
    local FORMER="${S}etc${S}openvocs${S}ov_mc_vocs"

    for FILE in "$CONFIG_SERVICES" "$DIR_OV_CC/config.json" \
        "$DIR_OV_CC/domains"/* "$DIR_FORMER/domains"/* \
        "$DIR_RECORDER/config.json" "$DIR_STATE_OV_CC"/config_store*.json \
        "$DIR_INITIAL"/_etc_*; do

        if [ ! -f "$FILE" ] || [ -L "$FILE" ]; then continue; fi

        sed -E -e "s#$FORMER${S}password\"#$PASSWORD_FILE\"#g" \
            -e "s#$FORMER${S}domains#$DIR_DOMAINS#g" \
            -e "s#$FORMER${S}([^\"/\\]+\.(crt|key)\")#$DIR_CERTIFICATE/\1#g" \
            -e "s#$FORMER\"#$DIR_STATE_VOCS\"#g" \
            -e "s#$FORMER${S}#$DIR_VOCS/#g" "$FILE" > "$WORK/moved"

        if ! cmp -s "$WORK/moved" "$FILE"; then
            cp -a "$FILE" "$BACKUP/${FILE//\//_}.ov_mc_vocs"
            put_file "$WORK/moved" "$FILE" 0600
        fi
    done

    # what this script created last, the name has the path of the file
    for FILE in "$DIR_INITIAL"/_etc_openvocs_ov_mc_vocs_domains_*; do
        if [ ! -f "$FILE" ]; then continue; fi
        NAME="${FILE##*_ov_mc_vocs_domains_}"
        mv -f "$FILE" "$DIR_INITIAL/${DIR_DOMAINS//\//_}_$NAME"
    done

    # Nothing which is there already is replaced. (none of it has to exist)
    move_to "$DIR_DOMAINS" "$DIR_FORMER/domains"/*
    move_to "$DIR_CERTIFICATE" "$DIR_FORMER"/*.crt "$DIR_FORMER"/*.key
    move_to "$DIR_STATE_VOCS" "$DIR_FORMER/auth" "$DIR_FORMER"/auth.old.* \
        "$DIR_FORMER/state.json"

    if [ -e "$DIR_FORMER/password" ] && [ ! -e "$PASSWORD_FILE" ]; then
        mv "$DIR_FORMER/password" "$PASSWORD_FILE"
    fi

    # files of the operator, e.g. a certificate with another ending
    for FILE in "$DIR_FORMER"/*; do
        case "${FILE##*/}" in
            mime | settings | domains | auth | state.json | password) ;;
            *) move_to "$DIR_VOCS" "$FILE" ;;
        esac
    done

    mv "$DIR_FORMER" "$BACKUP/ov_mc_vocs.$(date +%Y%m%d%H%M%S)"

    echo "The files of $DIR_FORMER, which is not used any more, were moved to"
    echo "$DIR_CERTIFICATE (certificate), $DIR_VOCS, $DIR_SERVICES and"
    echo "$DIR_STATE_VOCS. What was left is at $BACKUP."

    if grep -rlF ov_mc_vocs "$DIR_CONFIG" --include='*.json' --include='*.yaml' \
        --include='*.toml' > "$WORK/left" 2> /dev/null; then
        echo "WARNING: these files still name it, change them:"
        sed 's/^/    /' "$WORK/left"
    fi
    echo ""
}

# move_to DIRECTORY FILES...
function move_to() {

    local TO="$1"
    shift
    local FILE

    for FILE in "$@"; do
        if [ -e "$FILE" ] && [ ! -e "$TO/${FILE##*/}" ]; then
            mv "$FILE" "$TO/"
        fi
    done
}

# Run as openvocs (root if there is no such user): what it does within the
# directories of openvocs gains nothing by a link of openvocs there
function as_openvocs() {

    if id -u openvocs > /dev/null 2>&1; then
        setpriv --reuid=openvocs --regid=openvocs --clear-groups -- "$@"
    else
        "$@"
    fi
}

# Up to version 4.5.7 the files of this script were in DIR_STATE/ov_config,
# within the directory of openvocs: taken over if it is a directory of root
# (which openvocs did not replace), see DIR_INITIAL
function move_former_initial() {

    local FORMER="$DIR_STATE/ov_config"

    if [ ! -e "$FORMER" ] && [ ! -L "$FORMER" ]; then return 0; fi
    if [ -e "$DIR_INITIAL" ] || [ -L "$DIR_INITIAL" ]; then return 0; fi

    if [ -L "$FORMER" ] || [ ! -d "$FORMER" ] ||
        [ "$(stat -c %u -- "$FORMER")" != 0 ]; then
        echo "$FORMER is no directory of root: it is not taken over" >&2
        return 0
    fi

    mv -T -- "$FORMER" "$DIR_INITIAL"

    # (it may have been swapped for a link right before)
    if [ -L "$DIR_INITIAL" ] || [ ! -d "$DIR_INITIAL" ]; then
        echo "$FORMER was replaced meanwhile: it is not taken over" >&2
        rm -f -- "$DIR_INITIAL"
        return 0
    fi

    chown -R -h root:root "$DIR_INITIAL"
    in_dir "$DIR_INITIAL" chmod 0700 .
}

# Up to version 4.5.7 the DB of ov_cc was within its configuration directory,
# which ov_cc had to be able to write to (see DIR_DB_OV_CC): it is moved, and
# the configuration of ov_cc which names it is changed. Only the one of the
# packages (db/path /etc/openvocs/ov_cc): another one is left to its operator.
#
# Both directories may be of openvocs, which may have put links there (ov_cc of
# 4.5.7 wrote to both): the DB is moved and its directory created as openvocs,
# root only writes to DIR_INITIAL and the configuration (put_file).
function move_db_of_ov_cc() {

    local CONFIG="$DIR_OV_CC/config.json"
    local INITIAL="$DIR_INITIAL/${CONFIG//\//_}"
    local BACKUP="$DIR_INITIAL/backup"
    local S='\\?/'
    local FORMER="${S}etc${S}openvocs${S}ov_cc"
    local ACTIVE="" FILE NAME

    [ -f "$CONFIG" ] && [ ! -L "$CONFIG" ] || return 0
    grep -Eq "\"$FORMER($S)?\"" "$CONFIG" || return 0

    # it has the DB in memory, and would write it back
    if command -v systemctl > /dev/null 2>&1 &&
        systemctl is-active --quiet ov_cc.service; then
        ACTIVE="yes"
        systemctl stop ov_cc.service
    fi

    ( umask 077; mkdir -p "$BACKUP" )
    as_openvocs mkdir -p -m 0700 "$DIR_STATE_OV_CC" "$DIR_DB_OV_CC"

    if ! in_dir "$DIR_DB_OV_CC" true || ! in_dir "$DIR_OV_CC" true; then
        echo "The DB of ov_cc is not moved, one of these is a link:" >&2
        echo "    $DIR_OV_CC $DIR_DB_OV_CC" >&2
        echo "Check them, and run this again." >&2
        if [[ -n "$ACTIVE" ]]; then systemctl start ov_cc.service || true; fi
        return 0
    fi

    if [ -e "$DIR_DB_OV_CC/auth" ] || [ -e "$DIR_DB_OV_CC/state.json" ]; then
        echo "The configuration of ov_cc names its former DB at $DIR_OV_CC, and" >&2
        echo "there is one at $DIR_DB_OV_CC: nothing is moved, compare them and" >&2
        echo "set db/path of $CONFIG." >&2
        if [[ -n "$ACTIVE" ]]; then systemctl start ov_cc.service || true; fi
        return 0
    fi

    # as openvocs: a link of openvocs leads it only where it may write itself
    local MOVED="yes"
    for FILE in "$DIR_OV_CC/auth" "$DIR_OV_CC"/auth.old.* \
        "$DIR_OV_CC"/auth.new.* "$DIR_OV_CC/state.json"; do

        if [ ! -e "$FILE" ] && [ ! -L "$FILE" ]; then continue; fi
        NAME="${FILE##*/}"

        if [ -L "$FILE" ] ||
            ! as_openvocs mv -T -n -- "$FILE" "$DIR_DB_OV_CC/$NAME" ||
            [ -e "$FILE" ]; then
            echo "$FILE was not moved to $DIR_DB_OV_CC" >&2
            MOVED=""
        fi
    done

    if [[ -z "$MOVED" ]]; then
        echo "The DB of ov_cc is not moved completely: $CONFIG still names" >&2
        echo "$DIR_OV_CC. Move it by hand and set db/path." >&2
        if [[ -n "$ACTIVE" ]]; then systemctl start ov_cc.service || true; fi
        return 0
    fi

    # the path of the DB only, not the ones below DIR_OV_CC (domains)
    for FILE in "$CONFIG" "$INITIAL"; do

        if [ ! -f "$FILE" ] || [ -L "$FILE" ]; then continue; fi

        sed -E -e "s#\"$FORMER($S)?\"#\"$DIR_DB_OV_CC\"#g" "$FILE" \
            > "$WORK/moved"

        if ! cmp -s "$WORK/moved" "$FILE"; then
            cp -p -- "$FILE" "$BACKUP/${FILE//\//_}.4.5.7"
            put_file "$WORK/moved" "$FILE" 0640
        fi
    done

    # the configuration is of root from now on, see protect_config
    protect_config

    if [[ -n "$ACTIVE" ]]; then
        systemctl start ov_cc.service || true
    fi

    echo "The DB of ov_cc was moved from $DIR_OV_CC to $DIR_DB_OV_CC, which"
    echo "$CONFIG names now. The former configuration is at $BACKUP."
}

WORK="$(mktemp -d)"
trap clean_up EXIT

# --service: what is there before, its owner stays as it is (see fix_ownership)
if [[ -n "$SERVICE" ]]; then
    find "$DIR_CONFIG" "$DIR_STATE" "$DIR_LOG" -print0 2> /dev/null |
        sort -z > "$WORK/before" || true
fi

# before anything of DIR_INITIAL is read or written
move_former_initial

# Moving the files of 4.0.3 changes them, which --service does not
if [[ -n "$SERVICE" ]]; then
    if [ -d "$DIR_FORMER" ]; then
        echo "There are files of 4.0.3 at $DIR_FORMER: run ov_config.sh with the" >&2
        echo "name of this server to move them." >&2
        exit 1
    fi
else
    rename_former_config
    move_former_files
fi

# (--service as well: the package of ov_cc runs it for an update)
if [[ "${SERVICE:-cc}" == "cc" ]]; then
    move_db_of_ov_cc
fi

#-------------------------------------------------------------------------------

# The parameters of the last run
PARAMETERS_FILE="$DIR_INITIAL/parameters"
PARAMETERS="name=$IP
services=$SERVICES_NAME
stun=${OV_STUN_HOST:-}:${OV_STUN_PORT:-}
recorder=$SETUP_RECORDER"

# The same, written by a version with the host of Asterisk
FORMER_PARAMETERS="name=$IP
asterisk=
services=$SERVICES_NAME
stun=${OV_STUN_HOST:-}:${OV_STUN_PORT:-}"

SAME_PARAMETERS=""

if [ -e "$PARAMETERS_FILE" ]; then

    if [[ "$(cat "$PARAMETERS_FILE")" == "$PARAMETERS" ]]; then
        SAME_PARAMETERS="yes"
    elif [[ -z "$SETUP_RECORDER" ]] &&
        [[ "$(cat "$PARAMETERS_FILE")" == "$FORMER_PARAMETERS" ]]; then
        SAME_PARAMETERS="yes"
    fi

# Configured by a version which did not keep them: at least the name is the same
elif grep -qF "\"name\":\"$IP\"" "$DIR_DOMAINS/domain.json" 2> /dev/null; then
    SAME_PARAMETERS="yes"
fi

#-------------------------------------------------------------------------------

function generate_config_domain() {

    mkdir -p "$DIR_DOMAINS"
    install_config "$DIR_DOMAINS/domain.json" <<EOF
{
   "name":"$IP",
   "path":"$DIR_HTML",
   "certificate": {
    "file" : "$DIR_CERTIFICATE/$IP.crt",
    "key": "$DIR_CERTIFICATE/$IP.key"
  }
}
EOF
}

#-------------------------------------------------------------------------------

# The config of the services which are daemons of ov_cc (ov_cc_vocs,
# ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_interconnect), the same for each
# of them: how to connect to ov_cc.
function generate_config_services() {

    install_config "$CONFIG_SERVICES" <<EOF
# How the services of this host connect to ov_cc, whatever else they need is set
# there. Created by ov_config.sh.

log:
  systemd: true
  file: stdout
  level: info

control:
  # name of this host at ov_cc
  name: "$SERVICES_NAME"

  socket:
    host: "$CONTROL_HOST"
    port: $CONTROL_PORT
    type: TLS

  # own certificate, and the one of ov_cc
  certificate:
    certificate: "$DIR_SERVICES/services.crt"
    key: "$DIR_SERVICES/services.key"
    ca:
      file: "$DIR_SERVICES/control.crt"

  # users of the DB of ov_cc, and the files with their passwords
  login:
    user: "$SERVICES_USER"
    path: "$SERVICES_PASSWORD_FILE"

  login_vocs:
    user: "$VOCS_USER"
    path: "$VOCS_PASSWORD_FILE"
EOF

}

#-------------------------------------------------------------------------------

function generate_config_ov_cc() {

    mkdir -p "$DIR_OV_CC/domains" "$DIR_STATE_OV_CC"
    in_dir "$DIR_STATE_OV_CC" chmod 0700 .
    install_config "$DIR_OV_CC/config.json" <<EOF
{
  "log" : {
    "systemd" : true,
    "file" : "stdout",
    "level" : "info"
  },
  "io" :
  {
    "domain" :
    {
      "path" : "$DIR_OV_CC/domains"
    }
  },
  "control" :
  {
    "domain" : "$IP",
    "path" : "$DIR_STATE_OV_CC",
    "messages" :
    {
      "path" : "$DIR_LOG/messages",
      "key" : "$DIR_STATE_OV_CC/log.key",
      "days" : 10,
      "max_mb" : 10240
    },
    "admins" : [ "admin" ],
    "daemon_users" : [ "$SERVICES_USER" ],
    "vocs_users" : [ "$VOCS_USER" ],
    "daemon_identities" :
    [
      { "user" : "$VOCS_USER", "type" : "vocs" }
    ],
    "socket" :
    {
      "host" : "$CONTROL_HOST",
      "port" : $CONTROL_PORT,
      "type" : "TLS"
    },
    "certificate" :
    {
      "certificate" : "$DIR_SERVICES/control.crt",
      "key" : "$DIR_SERVICES/control.key",
      "ca" :
      {
        "client_ca" : "$DIR_SERVICES/services.crt"
      }
    },
    "ldap" :
    {
      "enabled" : false
    }
  },
  "db" :
  {
    "path" : "$DIR_DB_OV_CC",
    "timeout" :
    {
      "ldap_request_usec" : 5000000,
      "threadlock timeout (usec)" : 1000000,
      "state snapshot (sec)" : 60,
      "auth snapshot (sec)" : 300
    },
    "password" :
    {
      "length" : 32
    }
  },
  "webserver" :
  {
    "socket" :
    {
      "host" : "$IP",
      "port" : $OV_CC_WEB_PORT,
      "type" : "TLS"
    }
  }
}
EOF

    install_config "$DIR_OV_CC/domains/domain.json" <<EOF
{
   "name":"$IP",
   "path":"$DIR_HTML_OV_CC",
   "certificate": {
    "file" : "$DIR_CERTIFICATE/$IP.crt",
    "key": "$DIR_CERTIFICATE/$IP.key"
  }
}
EOF
}

#-------------------------------------------------------------------------------

# What ov_cc assigns to the services of this host. ov_cc writes this file as
# well (set_configuration), see replace_file.
function generate_config_store() {

    local STORE="$DIR_STATE_OV_CC/config_store.json"
    local INITIAL="$DIR_STATE_OV_CC/config_store.initial.json"
    local NEW="$WORK/store"

    cat > "$NEW" <<EOF
{
  "vocs" :
  {
    "$SERVICES_NAME" :
    {
      "domain" : "$IP",
      "io" :
      {
        "domain" :
        {
          "path" : "$DIR_DOMAINS"
        }
      },
      "webserver" :
      {
        "socket" :
        {
          "host" : "$IP",
          "port" : 443,
          "type" : "TLS"
        }
      },
      "db" :
      {
        "path" : "$DIR_STATE_VOCS",
        "timeout" :
        {
          "ldap_request_usec" : 5000000,
          "threadlock timeout (usec)" : 1000000,
          "state snapshot (sec)" : 60,
          "auth snapshot (sec)" : 300
        },
        "password" :
        {
          "length" : 32
        }
      },
      "session" :
      {
        "path" : "$DIR_STATE/sessions"
      },
      "frontend" :
      {
        "socket" :
        {
          "host" : "$ICE_PROXY_HOST",
          "port" : $ICE_PROXY_PORT,
          "type" : "TCP"
        },
        "password" :
        {
          "path" : "$PASSWORD_FILE"
        }
      },
      "backend" :
      {
        "socket" :
        {
          "host" : "$MIXER_HOST",
          "port" : $MIXER_PORT,
          "type" : "TCP"
        },
        "password" :
        {
          "path" : "$PASSWORD_FILE"
        }
      },
      "vad" :
      {
        "socket" :
        {
          "host" : "$VAD_HOST",
          "port" : $VAD_PORT,
          "type" : "TCP"
        },
        "password" :
        {
          "path" : "$PASSWORD_FILE"
        }
      }$RECORDER_PLUGIN
    }
  },
  "mixer" :
  {
    "$SERVICES_NAME" :
    {
      "mixer" :
      {
        "manager" :
        {
          "host" : "$MIXER_HOST",
          "port" : $MIXER_PORT,
          "type" : "TCP"
        },
        "login" :
        {
          "path" : "$PASSWORD_FILE"
        },
        "agc" :
        {
          "enabled" : true
        },
        "vad" :
        {
          "enabled" : true,
          "zero_crossings_rate_hertz" : 10000,
          "powerlevel_density_dbfs" : -50
        },
        "sample_rate_hz" : 48000,
        "noise" : -70,
        "max_num_frames" : 100,
        "frame_buffer" : 10,
        "rtp_keepalive" : true,
        "normalize_mixed_by_root" : false
      }
    }
  },
  "vad" :
  {
    "$SERVICES_NAME" :
    {
      "vad" :
      {
        "socket" :
        {
          "host" : "$VAD_HOST",
          "port" : $VAD_PORT,
          "type" : "TCP"
        },
        "login" :
        {
          "path" : "$PASSWORD_FILE"
        },
        "vad" :
        {
          "zero_crossings_rate_hertz" : 10000,
          "powerlevel_density_dbfs" : -50
        },
        "limits" :
        {
          "activate" : 3,
          "deactivate" : 25
        }
      }
    }
  },
  "ice_proxy" :
  {
    "$SERVICES_NAME" :
    {
      "proxy" :
      {
        "multiplexing" : true,
        "dynamic" :
        {
         "port" :
         {
          "min" : 1025,
          "max" : 65535
         }$STUN_SERVER
        },
        "login" :
        {
          "path" : "$PASSWORD_FILE"
        },
        "ssl" :
        {
          "certificate" : "$DIR_CERTIFICATE/$IP.crt",
          "key" :  "$DIR_CERTIFICATE/$IP.key",
          "CA file" : "$DIR_CERTIFICATE/$IP.crt"
        },
        "manager" :
        {
          "host" : "$ICE_PROXY_HOST",
          "port" : $ICE_PROXY_PORT,
          "type" : "TCP"
        },
        "external" :
        {
             "host" : "$ICE_PROXY_EXTERNAL_HOST",
             "port" : $ICE_PROXY_EXTERNAL_PORT,
             "type" : "UDP"
        },
        "internal" :
        {
             "host" : "$ICE_PROXY_EXTERNAL_HOST",
             "port" : 0,
             "type" : "UDP"
        },
        "limits":
        {
           "transaction lifetime (usec)": 15000000
        }
      }
    }
  }
}
EOF

    replace_file "$NEW" "$STORE" "$INITIAL"
}

#-------------------------------------------------------------------------------

#-------------------------------------------------------------------------------

# The certificate of the web servers. Created once, kept afterwards: it may be
# the one of the operator.
function generate_certificates() {

    if [ -s "$DIR_CERTIFICATE/$IP.key" ] && [ -s "$DIR_CERTIFICATE/$IP.crt" ]; then

        CERTIFICATE_KEPT="yes"
        openssl x509 -in "$DIR_CERTIFICATE/$IP.crt" -noout -checkend 0 \
            > /dev/null 2>&1 || CERTIFICATE_KEPT="expired"
        return
    fi

    # one of both: not enough to be used, but not to be lost
    if [[ -n "$SERVICE" ]] &&
        { [ -e "$DIR_CERTIFICATE/$IP.key" ] || [ -e "$DIR_CERTIFICATE/$IP.crt" ]; }; then
        echo "WARNING: only one of $DIR_CERTIFICATE/$IP.crt and $IP.key is there," >&2
        echo "it is not replaced. Add the other one." >&2
        CERTIFICATE_KEPT="expired"
        return
    fi

    local FILE
    for FILE in "$DIR_CERTIFICATE/$IP.key" "$DIR_CERTIFICATE/$IP.crt"; do
        if [ -s "$FILE" ]; then back_up "$FILE"; fi
    done

    local alt_names_block
    if is_ip_address "$IP"; then
        alt_names_block="IP.1 = $IP
IP.2 = 127.0.0.1"
    else
        alt_names_block="DNS.1 = $IP
IP.1 = 127.0.0.1"
    fi

    local NAME="$IP"
    local CONF="$WORK/ssl.cnf"
    local DAYS=365
    local KEY_TYPE="${OV_KEY_TYPE:-rsa}"
    local NEWKEY_ARGS=()

    cat > "$CONF" <<EOF
#
# Standard OpenSSL configuration file to generate self-signed certificates
#

[ req ]

default_bits        = 4096
distinguished_name  = req_distinguished_name
req_extensions      = req_ext
x509_extensions     = v3_req
prompt              = no

[ req_distinguished_name ]

countryName            = DE
stateOrProvinceName    = Berlin
localityName           = Berlin
organizationName       = DLR e.V.
organizationalUnitName = openvocs
commonName             = $IP
emailAddress           = dlr@openvocs.de

[ req_ext ]

subjectAltName = @alt_names

[ v3_req ]

subjectAltName = @alt_names

[ alt_names ]

$alt_names_block
EOF

    case "$KEY_TYPE" in
       rsa)
          NEWKEY_ARGS=(-newkey rsa:4096)
          ;;
       ecdsa)
          NEWKEY_ARGS=(-newkey ec -pkeyopt ec_paramgen_curve:P-384)
          ;;
       mldsa65)
          NEWKEY_ARGS=(-newkey ML-DSA-65)
          ;;
    esac

    openssl req -x509 "${NEWKEY_ARGS[@]}" -nodes \
        -keyout "$WORK/key" \
        -days "$DAYS" \
        -out "$WORK/crt" \
        -extensions v3_req \
        -config "$CONF"

    put_file "$WORK/key" "$DIR_CERTIFICATE/$NAME.key" 0600
    put_file "$WORK/crt" "$DIR_CERTIFICATE/$NAME.crt" 0644
}

#-------------------------------------------------------------------------------

# The password the services (mixers, VAD, ICE proxy) log in with at
# ov_cc_vocs. Created once, kept afterwards.
function generate_password() {

    if [ ! -s "$PASSWORD_FILE" ]; then
        head -c 32 /dev/urandom | base64 > "$WORK/password"
        put_file "$WORK/password" "$PASSWORD_FILE" 0600
    fi
}

#-------------------------------------------------------------------------------

# A self signed certificate for the connections between ov_cc and the
# services, which trust exactly this one. Created once, kept afterwards.
#
# The one of ov_cc is for its address: a name would be sent to ov_cc, which
# answers with the certificate of the web domain of that name, or refuses it.
function generate_internal_certificate() {

    local NAME="$1"
    local SUBJECT="$2"
    local ALT_NAME="$3"

    if [ -s "$DIR_SERVICES/$NAME.key" ] && [ -s "$DIR_SERVICES/$NAME.crt" ]; then
        return
    fi

    if [[ -n "$SERVICE" ]] &&
        { [ -e "$DIR_SERVICES/$NAME.key" ] || [ -e "$DIR_SERVICES/$NAME.crt" ]; }; then
        echo "WARNING: only one of $DIR_SERVICES/$NAME.crt and $NAME.key is there," >&2
        echo "it is not replaced." >&2
        return
    fi

    cat > "$WORK/$NAME.cnf" <<EOF
[ req ]
distinguished_name = dn
x509_extensions    = ext
prompt             = no

[ dn ]
commonName = $SUBJECT

[ ext ]
subjectAltName = $ALT_NAME
EOF

    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-384 -nodes \
        -keyout "$WORK/$NAME.key" \
        -out "$WORK/$NAME.crt" \
        -days 3650 \
        -config "$WORK/$NAME.cnf"

    put_file "$WORK/$NAME.key" "$DIR_SERVICES/$NAME.key" 0600
    put_file "$WORK/$NAME.crt" "$DIR_SERVICES/$NAME.crt" 0644
}

#-------------------------------------------------------------------------------

# A user services log in with at ov_cc. It has a domain of its own in the DB, so
# nothing else of the DB is touched. Created once, kept afterwards.
function generate_user() {

    local NAME="$1"
    local FILE="$2"
    local DOMAIN_DIR="$DIR_DB_OV_CC/auth/$NAME"
    local HASH

    if [ -s "$FILE" ] && [ -s "$DOMAIN_DIR/config.json" ]; then
        return
    fi

    # The password of the services of another host, or the user of an ov_cc
    # elsewhere: a new one would lock them out
    if [[ -n "$SERVICE" ]] && { [ -e "$FILE" ] || [ -e "$DOMAIN_DIR" ]; }; then
        return
    fi

    head -c 32 /dev/urandom | base64 > "$WORK/password"

    # the last line of its output is the JSON of the DB
    HASH="$(ov_password < "$WORK/password" | tail -n 1)"
    if [[ "$HASH" != "{"*"}" ]]; then
        echo "ov_password created no hash for the user $NAME" >&2
        exit 1
    fi

    cat > "$WORK/user" <<EOF
{
  "id" : "$NAME",
  "users" :
  {
    "$NAME" :
    {
      "id" : "$NAME",
      "password" : $HASH
    }
  }
}
EOF

    # The password is the last one: the next run would take a new password for
    # the one of the user in the DB.
    in_dir "$(dirname "$FILE")" rm -f -- "$(basename "$FILE")"
    mkdir -p "$DOMAIN_DIR"
    put_file "$WORK/user" "$DOMAIN_DIR/config.json" 0600
    put_file "$WORK/password" "$FILE" 0600
}

#-------------------------------------------------------------------------------

# The example DB of the package openvocs-cc: the domain localhost with the user
# admin and example users. Only for an ov_cc which has neither a configuration
# nor a DB (but the users of the services): once ov_cc has one, it is its own,
# what ov_cc removed from it is not created again.
function install_example_db() {

    local DOMAIN FILE

    [ -d "$EXAMPLE_DB" ] || return 0
    [ ! -e "$DIR_OV_CC/config.json" ] || return 0

    for DOMAIN in "$DIR_DB_OV_CC/auth"/*; do
        case "${DOMAIN##*/}" in
            "$SERVICES_USER" | "$VOCS_USER" | '*') ;;
            *) return 0 ;;
        esac
    done

    (cd "$EXAMPLE_DB" && find . -type f -print0) |
        while IFS= read -r -d '' FILE; do
            FILE="${FILE#./}"
            ( umask 077; mkdir -p "$(dirname "$DIR_DB_OV_CC/auth/$FILE")" )
            put_file "$EXAMPLE_DB/$FILE" "$DIR_DB_OV_CC/auth/$FILE" 0600
        done
}

#-------------------------------------------------------------------------------

# The user admin of the packages has the password admin, which is public: it
# gets a random one. Not if it has another one already.
function generate_admin_password() {

    local FILES=()
    local FILE

    for FILE in "$DIR_DB_OV_CC" "$DIR_STATE_VOCS"; do
        FILE="$FILE/auth/localhost/config.json"
        if [ -s "$FILE" ] && grep -qF "$EXAMPLE_HASH" "$FILE"; then
            FILES+=("$FILE")
        fi
    done

    if [ ${#FILES[@]} -eq 0 ]; then return; fi

    # they have the DB in memory, and would write it back
    if command -v systemctl > /dev/null 2>&1 &&
        { systemctl is-active --quiet ov_cc.service ||
          systemctl is-active --quiet ov_cc_vocs.service; }; then
        ADMIN_PASSWORD_KEPT="yes"
        return
    fi

    local PASSWORD JSON HASH SALT WORKFACTOR OWNER
    PASSWORD="$(head -c 15 /dev/urandom | base64)"
    JSON="$(ov_password <<< "$PASSWORD" | tail -n 1)"
    HASH="$(sed -n 's/.*"hash" *: *"\([^"]*\)".*/\1/p' <<< "$JSON")"
    SALT="$(sed -n 's/.*"salt" *: *"\([^"]*\)".*/\1/p' <<< "$JSON")"

    WORKFACTOR="$(sed -n 's/.*"workfactor" *: *\([0-9]*\).*/\1/p' <<< "$JSON")"

    if [ -z "$HASH" ] || [ -z "$SALT" ] || [ -z "$WORKFACTOR" ]; then
        echo "ov_password created no hash for the user admin" >&2
        exit 1
    fi

    # The example has no workfactor. (base64 has no | and no &)
    # (the new file gets the owner of the former one)
    for FILE in "${FILES[@]}"; do
        OWNER="$(stat -c %u:%g -- "$FILE")"
        read_file "$FILE" |
            sed -e "s|\"$EXAMPLE_HASH\"|\"$HASH\", \"workfactor\":$WORKFACTOR|" \
            -e "s|$EXAMPLE_SALT|$SALT|" > "$WORK/admin"
        put_file "$WORK/admin" "$FILE" 0600
        in_dir "$(dirname "$FILE")" chown -h -- "$OWNER" "$(basename "$FILE")"
    done

    ADMIN_PASSWORD="$PASSWORD"

    # The output of a package ends up in the logs of apt and zypper: there it
    # is in a file of root only
    if [[ -n "$SERVICE" ]]; then
        ( umask 077; mkdir -p "$DIR_INITIAL" )
        in_dir "$DIR_INITIAL" chown root:root .
        in_dir "$DIR_INITIAL" chmod 0700 .
        echo "$PASSWORD" > "$WORK/admin_password"
        put_file "$WORK/admin_password" "$ADMIN_PASSWORD_FILE" 0600
    fi
}

#-------------------------------------------------------------------------------

# --service: only what this run created belongs to the services, and the
# directory of ov_cc (its DB is there, the files of the package are of root).
# What was there before is left as it is.
function fix_ownership_service() {

    local FILE

    [ -e "$WORK/before" ] || return 0

    find "$DIR_CONFIG" "$DIR_STATE" "$DIR_LOG" -print0 2> /dev/null |
        sort -z > "$WORK/after"

    # the configuration is of root, readable by the services (see
    # protect_config), the state and the logs are theirs
    comm -z -13 "$WORK/before" "$WORK/after" |
        while IFS= read -r -d '' FILE; do
            case "$FILE" in
                "$DIR_CONFIG"/*)
                    in_dir "$(dirname "$FILE")" \
                        chown -h root:openvocs -- "$(basename "$FILE")"
                    if [ -L "$FILE" ]; then
                        :
                    elif [ -d "$FILE" ]; then
                        in_dir "$FILE" chmod 0750 .
                    else
                        in_dir "$(dirname "$FILE")" \
                            chmod g+r,g-wx,o-rwx -- "$(basename "$FILE")"
                    fi
                    ;;
                *) in_dir "$(dirname "$FILE")" \
                    chown -h openvocs:openvocs -- "$(basename "$FILE")" ;;
            esac
        done

    if [[ "$SERVICE" == "cc" ]]; then
        protect_json "$DIR_DB_OV_CC/auth"
    fi
}

# /etc/openvocs is of root, the group openvocs reads it: the services read
# their configuration, none writes to it (ProtectSystem=strict). The directory
# itself stays 1775 (see the postinst of openvocs-common), this script 0755 of
# root. Each entry below it is changed by chown -R -h, which follows no link,
# as a name within that directory of root (the sticky bit keeps openvocs from
# replacing what is of root). chmod only on what is of root by then, which
# openvocs cannot replace by a link.
function protect_config() {

    local SCRIPT="$DIR_CONFIG/ov_config.sh"

    id -u openvocs > /dev/null 2>&1 || return 0
    [ -d "$DIR_CONFIG" ] && [ ! -L "$DIR_CONFIG" ] || return 0

    find -P "$DIR_CONFIG" -mindepth 1 -maxdepth 1 ! -path "$SCRIPT" \
        -exec chown -R -h root:openvocs {} +

    find -P "$DIR_CONFIG" -mindepth 1 -path "$SCRIPT" -prune -o -user root \
        \( -type d -exec chmod 0750 {} + \) -o -user root \
        \( -type f -exec chmod g+r,g-wx,o-rwx {} + \)
}

# The JSON files of DIRS are readable by their owner only (the password hashes
# of the packages are readable by everybody). chmod follows a link: as
# openvocs, which owns them, if there is that user.
function protect_json() {

    local AS=()

    if id -u openvocs > /dev/null 2>&1; then
        AS=(setpriv --reuid=openvocs --regid=openvocs --clear-groups --)
    fi

    (cd / && "${AS[@]}" find -P "$@" -type f -name '*.json' \
        -exec chmod 0600 {} +) 2> /dev/null || true
}

function fix_ownership() {

    if [[ -n "$SERVICE" ]]; then
        if id -u openvocs >/dev/null 2>&1; then
            fix_ownership_service
        fi
        return 0
    fi

    local SCRIPT="$DIR_CONFIG/ov_config.sh"

    if id -u openvocs >/dev/null 2>&1; then
        # Root runs this script: the services must neither change nor replace it.
        # (sticky: only root removes or renames what is owned by root, so once
        # it is of root, it is no link)
        if [ -d "$DIR_CONFIG" ] && [ ! -L "$DIR_CONFIG" ]; then
            chown -h root:openvocs "$DIR_CONFIG"
            chmod 1775 "$DIR_CONFIG"
        fi
        if [ -f "$SCRIPT" ] && [ ! -L "$SCRIPT" ]; then
            chown -h root:root "$SCRIPT"
            [ -L "$SCRIPT" ] || chmod 0755 "$SCRIPT"
        fi

        # what only this script uses, see DIR_INITIAL
        if [ -d "$DIR_INITIAL" ] && [ ! -L "$DIR_INITIAL" ]; then
            chown -R root:root "$DIR_INITIAL"
            in_dir "$DIR_INITIAL" chmod 0700 .
        fi

        protect_config

        # Each entry directly below DIR_STATE, by chown -R -h: it follows no
        # link, and opens what is below by the directory it is in (a path of
        # several names, which find would hand over, could be redirected by
        # a directory swapped for a link meanwhile)
        if [ -d "$DIR_STATE" ] && [ ! -L "$DIR_STATE" ]; then
            chown -h openvocs:openvocs "$DIR_STATE"
            find -P "$DIR_STATE" -mindepth 1 -maxdepth 1 \
                -exec chown -R -h openvocs:openvocs {} +
        fi
        if [ -d "$DIR_LOG" ] && [ ! -L "$DIR_LOG" ]; then
            chown -R openvocs:openvocs "$DIR_LOG"
        fi
    fi

    protect_json "$DIR_DB_OV_CC/auth" "$DIR_STATE_VOCS"
}

###############################################################################
#                                     MAIN
###############################################################################

echo "start creating config at: $DIR_CONFIG"
if [[ -n "$SERVICE" ]]; then
    echo "of $SERVICE with the name $IP, only the files which are missing"
fi
echo ""

mkdir -p "$DIR_CERTIFICATE" "$DIR_STATE/sessions" "$DIR_STATE_VOCS" "$DIR_LOG"
in_dir "$DIR_STATE/sessions" chmod 0700 .
in_dir "$DIR_STATE_VOCS" chmod 0700 .
mkdir -p "$DIR_OV_CC" "$DIR_SERVICES"
( umask 077; mkdir -p "$DIR_STATE_OV_CC" "$DIR_DB_OV_CC" )
in_dir "$DIR_STATE_OV_CC" chmod 0700 .
in_dir "$DIR_DB_OV_CC" chmod 0700 .
cd "$DIR_CONFIG"

# Passwords and certificates first: if this fails, the former configuration is
# still in use. Each service needs those of the connection to ov_cc.
if [[ "${SERVICE:-cc}" == "cc" ]]; then
    install_example_db
fi
generate_password
generate_internal_certificate control "ov_cc" "IP:$CONTROL_HOST"
generate_internal_certificate services "ov_services" "DNS:ov-services"
generate_user "$SERVICES_USER" "$SERVICES_PASSWORD_FILE"
generate_user "$VOCS_USER" "$VOCS_PASSWORD_FILE"

# what each service needs besides: the web servers and the ICE proxy the
# certificate of this host, ov_cc its own configuration and the one it assigns,
# the daemons config.yaml
case "${SERVICE:-all}" in
    all)
        generate_certificates
        generate_config_domain
        generate_config_ov_cc
        generate_config_services
        generate_config_store
        ;;
    cc)
        generate_certificates
        generate_config_ov_cc
        generate_config_store
        ;;
    vocs)
        generate_certificates
        generate_config_domain
        generate_config_services
        ;;
    ice_proxy)
        generate_certificates
        generate_config_services
        ;;
    mixer | vad | interconnect | daemon)
        generate_config_services
        ;;
esac

if [[ -n "$SETUP_RECORDER" ]]; then
    generate_config_recorder
fi

# --service: the one of a run with the name of the operator stays
if [[ -z "$SERVICE" ]] || [ ! -e "$PARAMETERS_FILE" ]; then
    echo "$PARAMETERS" > "$WORK/parameters"
    ( umask 077; mkdir -p "$DIR_INITIAL" )
    put_file "$WORK/parameters" "$PARAMETERS_FILE" 0600
fi

# shown once, so it is the last one
if [[ "${SERVICE:-cc}" == "cc" ]]; then
    generate_admin_password
fi

cd "$CWD"

echo ""
echo "!!! NOTE !!!"
echo ""
if [[ "${SERVICE:-all}" =~ ^(mixer|vad|interconnect|daemon)$ ]]; then
    : # no certificate of this host
elif [[ -z "$CERTIFICATE_KEPT" ]]; then
    echo "The generated certificate is self signed, use your own for operations:"
    echo "replace $DIR_CERTIFICATE/$IP.crt and $IP.key,"
    echo "they are kept if this runs again."
elif [[ "$CERTIFICATE_KEPT" == "expired" ]]; then
    echo "WARNING: the certificate $DIR_CERTIFICATE/$IP.crt is"
    echo "expired or not readable. Replace it, or remove it and its key and run this"
    echo "again for a new one which is self signed."
else
    echo "The certificate $DIR_CERTIFICATE/$IP.crt is kept."
fi
echo ""
if [[ -n "$ADMIN_PASSWORD" ]] && [[ -n "$SERVICE" ]]; then
    echo "The user admin has a new password. It is in $ADMIN_PASSWORD_FILE,"
    echo "readable by root only. Read it, then remove the file:"
    echo ""
    echo "    sudo cat $ADMIN_PASSWORD_FILE"
    echo "    sudo rm $ADMIN_PASSWORD_FILE"
    echo ""
elif [[ -n "$ADMIN_PASSWORD" ]]; then
    echo "The user admin has a new password, it is shown only here:"
    echo ""
    echo "    $ADMIN_PASSWORD"
    echo ""
elif [[ -n "$ADMIN_PASSWORD_KEPT" ]]; then
    echo "WARNING: the password of the user admin is admin, which everybody knows."
    echo "It is not changed while ov_cc or ov_cc_vocs run: change it at ov_cc, or stop"
    echo "them and run this again."
    echo ""
fi
echo "The passwords of the example users (user1, user2, ...) are their user names,"
echo "change them for operations."
echo "The services log in with the password of $PASSWORD_FILE."
echo ""
echo "ov_cc is at https://$IP:$OV_CC_WEB_PORT, it has the configuration of the"
echo "ICE proxy, the mixers and of ov_cc_vocs. Restart openvocs.target to use the new one."
if [[ -n "$SETUP_RECORDER" ]]; then
    echo ""
    echo "The recorders use $DIR_RECORDER/config.json, and record to"
    echo "$DIR_STATE/recordings. Start one for each loop recorded at the same time:"
    echo "    systemctl enable --now ov_recorder@1 ov_recorder@2"
fi
if [ ${#BACKUPS[@]} -gt 0 ]; then
    echo ""
    echo "Replaced, as this ran with other parameters. The former files are:"
    printf '    %s\n' "${BACKUPS[@]}"
fi
if [ ${#KEPT[@]} -gt 0 ]; then
    echo ""
    echo "This version creates other files than the one before. Yours are kept, compare"
    echo "them with the new ones, and take over what you need:"
    printf '    %s\n' "${KEPT[@]}"
fi
if [[ -z "${OV_STUN_HOST:-}" ]]; then
    echo ""
    echo "No STUN server is configured for the ICE proxy: behind NAT, set"
    echo "OV_STUN_HOST (and OV_STUN_PORT) to yours and run this again."
fi
if is_ip_address "$IP"; then
    echo ""
    echo "WARNING: $IP is an IP address. Nobody is able to log in at ov_cc with it:"
    echo "browsers refuse the second factor (WebAuthn) at an IP address. Run this"
    echo "again with the name of this server, which has to resolve to its network"
    echo "address."
fi
echo ""
