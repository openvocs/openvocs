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
       ov_config.sh --service <cc|vocs|ice_proxy|mixer|vad|merge|interconnect|daemon>
                    [name]
       ov_config.sh --check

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

If a user admin with the password of the example is found (admin, which is
public), it gets a random one, ov_cc is stopped for that and started again.

--check changes nothing: the exit code is 3 if --service cc has something to do
though all files are there (that password, a DB of ov_cc which was left behind
in /etc/openvocs/ov_cc), 0 if not.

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

# (without it the password of the example was not found, and nothing said so)
if ! command -v awk > /dev/null 2>&1; then
    echo "ov_config.sh: awk is missing" >&2
    exit 1
fi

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

# loopback_of NAME: its first address, if that is one of this host only. Nothing
# if there is none, or if the DNS does not answer in time
function loopback_of() {
    local ADDRESS
    ADDRESS="$(timeout 10 getent ahosts "$1" 2> /dev/null |
        awk 'NR == 1 { print $1 }')" || return 0
    case "$ADDRESS" in
        127.* | ::1 | ::ffff:127.*) echo "$ADDRESS" ;;
    esac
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
# - make_dir creates each missing directory within the one above, by its name,
#   after that one was checked as by in_dir (mkdir -p follows a link).
# - put_file creates a new file (O_EXCL, which never follows a link) with its
#   mode from umask, and renames it to FILE: a link there is replaced. No file
#   is written or chmoded by its path.
# - read_file does not follow a link, nor wait for a writer of a FIFO.
# - fix_ownership: chown -R does not follow links, chmod runs as openvocs.
#
# Not guarded: the moves of the files of 4.0.3 (move_former_files,
# rename_former_config).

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

# make_dir DIR...: mkdir -p for directories of openvocs, see above. One which
# is there is left as it is, also through a link: nothing is created then.
function make_dir() {

    local DIR TOP PARENT REST NAME

    for DIR in "$@"; do

        [ ! -d "$DIR" ] || continue

        PARENT=""
        for TOP in "$DIR_CONFIG" "$DIR_STATE" "$DIR_LOG" "$DIR_INITIAL"; do
            case "$DIR" in
                "$TOP" | "$TOP"/*) PARENT="$TOP" ;;
            esac
        done
        if [[ -z "$PARENT" ]]; then
            echo "$DIR is no directory of openvocs" >&2
            return 1
        fi

        # (within /etc, /var/lib or /var/log, which are root's)
        mkdir -p -- "$PARENT" || return 1

        REST="${DIR#"$PARENT"}"
        while [[ -n "${REST#/}" ]]; do
            REST="${REST#/}"
            NAME="${REST%%/*}"
            REST="${REST#"$NAME"}"
            in_dir "$PARENT" bash -c '[ -d "./$1" ] || mkdir -- "./$1"' \
                make_dir "$NAME" || return 1
            PARENT="$PARENT/$NAME"
        done
        in_dir "$PARENT" true || return 1
    done
}

# Write SOURCE to FILE, readable as MODE says, see above. A file which is
# there is replaced. It is on the disk once this returns, and its name too (a
# file system which cannot sync a directory is synced as a whole): after a
# power loss there is either the former file or all of the new one. Nothing is
# left of a file which could not be written.
function put_file() {

    local SOURCE="$1"
    local FILE="$2"
    local MODE="$3"
    local TMP=".ov_config.$$.$RANDOM$RANDOM"

    # (umask in the subshell of in_dir only)
    in_dir "$(dirname "$FILE")" bash -c '
        trap "rm -f -- \"\$2\"" EXIT
        umask "$(printf "%04o" $(( 0777 & ~$3 )))" &&
        dd if="$1" of="$2" conv=excl status=none &&
        sync -- "$2" &&
        mv -f -T -- "$2" "$4" &&
        { sync -- . 2> /dev/null || sync; }' put_file "$SOURCE" "$TMP" "$MODE" \
        "$(basename "$FILE")"
}

# chown_name OWNER FILE: chown of the name FILE (no link followed) within
# its directory. A file with another name as well (a hard link, which a
# service could have created in a directory of its own) is left as it is:
# it may be one of root. (fs.protected_hardlinks=1, the default of Debian
# and openSUSE, does not let them create one in the first place.)
function chown_name() {

    local OWNER="$1"
    local FILE="$2"

    in_dir "$(dirname "$FILE")" bash -c '
        if [ -f "$2" ] && [ ! -L "$2" ] && [ "$(stat -c %h -- "$2")" -gt 1 ]; then
            echo "$3 has more than one name (a hard link), its owner is" \
                "not changed" >&2
            exit 0
        fi
        chown -h -- "$1" "$2"' chown_name "$OWNER" "$(basename "$FILE")" \
        "$FILE"
}

# has_admins < JSON: is control/admins a non-empty array? Parsed by jq or
# python3 if there is one (neither is a dependency), else what it looks
# like: an "admins" with a non-empty array anywhere.
function has_admins() {

    local _JSON _HAS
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
        # (not grep -q at the end of a pipe: pipefail)
        if grep -Eq '"admins":\[[^]]' <<< "$(tr -d ' \t\r\n' <<< "$_JSON")"; then
            _HAS="yes"
        fi
    fi
    [ "$_HAS" = "yes" ]
}

# Print FILE, a regular file, not a link. (nonblock: one replaced by a FIFO
# after the check is empty, or an error: dd does not wait for its writer)
function read_file() {
    in_dir "$(dirname "$1")" bash -c '[ -f "$1" ] && [ ! -L "$1" ] &&
        dd if="$1" iflag=nofollow,nonblock status=none' read_file \
        "$(basename "$1")"
}

# json_passwords < JSON
#
# Prints a line HASH|SALT|WORKFACTOR|BLOCKSIZE|PARALLEL|USER for each password
# of a DB of ov_cc ("users" : { USER : { "password" : { ... } } }, wherever
# it is), and a line admin|USER for each one of control/admins of a
# configuration.
#
# json_passwords USER HASH PASSWORD < JSON
#
# Prints all of the JSON, with PASSWORD (JSON) in place of the password of
# USER with this HASH.
#
# awk, as neither jq nor python3 is a dependency. The records are split at the
# quotes: strings and what is between them take turns.
function json_passwords() {

    LC_ALL=C awk -v USER="${1:-}" -v OLD="${2:-}" -v NEW="${3:-}" '
        function out(t) {
            if (within) buffer = buffer t
            else if (USER != "") printf "%s", t
        }
        function scalar(v) {
            if (within == depth) field[key[depth]] = v
            else if (USER == "" && depth == 3 && type[3] == "[" &&
                type[2] == "{" && key[1] == "control" && key[2] == "admins")
                print "admin|" v
        }
        function number() {
            if (digits != "") scalar(digits)
            digits = ""
        }
        function password() {
            within = 0
            if (USER == "")
                print field["hash"] "|" field["salt"] "|" \
                    field["workfactor"] "|" field["blocksize"] "|" \
                    field["parallel"] "|" user
            else if (user == USER && field["hash"] == OLD) printf "%s", NEW
            else printf "%s", buffer
        }
        BEGIN { RS = "\""; depth = 0; within = 0; type[0] = "" }
        {
            out(NR > 1 ? "\"" : "")
        }
        string {
            out($0)
            text = text $0
            n = 0
            while (n < length($0) && substr($0, length($0) - n, 1) == "\\") n++
            if (n % 2) {
                text = text "\""
                next
            }
            string = 0
            gsub(/\\\//, "/", text)
            if (type[depth] == "{" && !colon) key[depth] = text
            else scalar(text)
            next
        }
        {
            for (i = 1; i <= length($0); i++) {
                c = substr($0, i, 1)
                if (c == "{" || c == "[") {
                    if (c == "{" && !within && depth > 2 &&
                        type[depth] == "{" && key[depth] == "password" &&
                        key[depth - 2] == "users") {
                        within = depth + 1
                        user = key[depth - 1]
                        buffer = ""
                        split("", field)
                    }
                    out(c)
                    depth++
                    type[depth] = c
                    key[depth] = ""
                    colon = 0
                } else if (c == "}" || c == "]") {
                    number()
                    out(c)
                    if (within && within == depth) password()
                    if (depth > 0) depth--
                } else {
                    if (c == ",") {
                        number()
                        colon = 0
                    } else if (c == ":") colon = 1
                    else if (c ~ /[0-9.eE+-]/) digits = digits c
                    out(c)
                }
            }
            digits = ""
            string = 1
            text = ""
        }'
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

    local CURRENT="$WORK/current"
    local THERE=""

    # --service: what is there is kept, whatever it is
    if [[ -n "$SERVICE" ]] && { [ -e "$FILE" ] || [ -L "$FILE" ]; }; then
        return
    fi

    # What is there is compared as a copy, read by read_file (no link
    # followed), not by its path: a service may replace it by a link at any
    # time. Something which is not a regular file (a link, a directory) is
    # never the same as NEW.
    rm -f -- "$CURRENT"
    if [ -e "$FILE" ] || [ -L "$FILE" ]; then
        if ! read_file "$FILE" > "$CURRENT" 2> /dev/null; then
            echo "$FILE is not a regular file (a link?)" >&2
            : > "$CURRENT"
            THERE="other"
        elif [ -s "$CURRENT" ]; then
            THERE="file"
        fi
    fi

    if [[ -n "$THERE" ]] && [[ -n "$SAME_PARAMETERS" ]]; then

        # another version of this script
        if ! cmp -s "$NEW" "$INITIAL" && ! cmp -s "$NEW" "$CURRENT"; then
            put_file "$NEW" "$INITIAL" 0600
            KEPT+=("$FILE, new: $INITIAL")
        fi

        return
    fi

    if [[ -n "$THERE" ]] && ! cmp -s "$NEW" "$CURRENT"; then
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

    make_dir "$DIR_RECORDER"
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

    # (fix_ownership needs WORK, see fix_ownership_service; an exit before
    # it is defined, e.g. for the files of 4.0.3, has nothing to fix)
    if [[ -n "$WORK" ]]; then
        if declare -F fix_ownership > /dev/null; then
            fix_ownership || true
        fi
        start_ov_cc || true
        rm -rf "$WORK"
    fi

    exit "$STATUS"
}

# The name of the last run (the other services have it already), or the one of
# this host
function service_name() {

    local NAME=""

    # (the one of root, see DIR_INITIAL; not through a link). Before the
    # directories are set (DIR_*): not by read_file, /var/lib/openvocs-config
    # is of root within /var/lib of root. Of 4.5.7 the former one, if it was
    # not moved yet (see move_former_initial, which runs later): only a
    # directory and file of root, read from within that directory, which
    # openvocs could swap within /var/lib/openvocs, not what is in it then.
    NAME="$(dd if=/var/lib/openvocs-config/parameters iflag=nofollow \
        status=none 2> /dev/null | sed -n 's/^name=//p' || true)"
    if [[ -z "$NAME" ]] && [ ! -e /var/lib/openvocs-config ] &&
        [ ! -L /var/lib/openvocs-config ]; then
        NAME="$( (
            cd -P -- /var/lib/openvocs/ov_config &&
                [ "$(pwd -P)" = "$(cd -P -- /var/lib/openvocs && pwd -P)/ov_config" ] &&
                [ "$(stat -c %u .)" = 0 ] && [ -f parameters ] &&
                [ ! -L parameters ] && [ "$(stat -c %u parameters)" = 0 ] &&
                dd if=parameters iflag=nofollow status=none
        ) 2> /dev/null | sed -n 's/^name=//p' || true)"
    fi

    if [[ -z "$NAME" ]]; then
        NAME="$(hostname -f 2> /dev/null || true)"
    fi
    if [[ -z "$NAME" ]] || [[ "$NAME" == "localhost" ]] ||
        [[ ! "$NAME" =~ ^[A-Za-z0-9:][A-Za-z0-9._:-]*$ ]]; then
        NAME="$(uname -n)"
    fi

    echo "$NAME"
}

# unit_runs UNIT: does it run, or is it about to start or to end (it has what
# it read in memory, and may write it back)? By what systemctl prints: within
# a chroot (an image which is built) it ignores the command and ends with 0,
# as if each unit ran.
function unit_runs() {

    case "$(unit_state "$1")" in
        active | activating | reloading | refreshing | deactivating) return 0 ;;
    esac
    return 1
}

function unit_state() {
    if command -v systemctl > /dev/null 2>&1; then
        systemctl is-active "$1" 2> /dev/null || true
    fi
}

# Stop ov_cc, which has the DB in memory and would write it back. clean_up
# starts it again, however this script ends. (activating: systemd starts it
# again within seconds, as after a crash.) One which is about to end is waited
# for: stopped by the operator it stays so, restarted by them it is stopped
# once it is up.
function stop_ov_cc() {

    local UNTIL=$((SECONDS + 60))

    while [[ "$(unit_state ov_cc.service)" == "deactivating" ]]; do
        if [ "$SECONDS" -ge "$UNTIL" ]; then return 1; fi
        sleep 0.2
    done

    unit_runs ov_cc.service || return 0

    OV_CC_STOPPED="yes"
    systemctl stop ov_cc.service
}

function start_ov_cc() {

    [[ -n "$OV_CC_STOPPED" ]] || return 0

    if ! systemctl start ov_cc.service; then
        echo "ov_cc was stopped, and does not start again. See why, and start it:" >&2
        echo "    sudo journalctl -u ov_cc" >&2
        echo "    sudo systemctl start ov_cc" >&2
    fi
    OV_CC_STOPPED=""
}

WORK=""
# ov_cc was stopped by this script, see stop_ov_cc
OV_CC_STOPPED=""
# the DB of ov_cc of 4.5.7 is left where it was, see move_db_of_ov_cc
DB_LEFT=""
# (where ov_cc finds it, set after move_db_of_ov_cc)
DB_USED=""

if [ "$EUID" -ne 0 ]; then
    echo "Please run as root" >&2
    exit 1
fi

# --service SERVICE [name]: what the package of SERVICE needs, see usage
SERVICE=""
CHECK=""
if [[ "${1:-}" == "--check" ]]; then
    CHECK="yes"
    set -- "$(service_name)"
elif [[ "${1:-}" == "--service" ]]; then
    SERVICE="${2:-}"
    case "$SERVICE" in
        cc | vocs | ice_proxy | mixer | vad | merge | interconnect | daemon) ;;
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

# "USER PASSWORD" of each admin this script gave a new one, see
# generate_admin_password
ADMIN_PASSWORDS=()
ADMIN_PASSWORD_KEPT=""

# The example DB of ov_cc, see install_example_db
EXAMPLE_DB="/usr/share/openvocs/ov_cc/auth"

# Password "admin" of resources/config/auth, the example DB
EXAMPLE_HASH="4Ky/Oh0Z9OSrG1vx4gZ4LVAFqhBmHoIb0h8vsxi/u/M="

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

MERGE_HOST="$ICE_INTERNAL_HOST"
MERGE_PORT=11614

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
    for SERVICE in ov_cc ov_cc_vocs; do
        if unit_runs "$SERVICE.service"; then
            echo "The files of $DIR_FORMER have to be moved: stop the services" >&2
            echo "(systemctl stop openvocs.target), and run this again." >&2
            exit 1
        fi
    done

    ( umask 077; make_dir "$BACKUP" "$DIR_STATE_VOCS" )
    make_dir "$DIR_CERTIFICATE" "$DIR_SERVICES" "$DIR_DOMAINS"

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
        "$DIR_FORMER/state.json" "$DIR_FORMER/format"

    if [ -e "$DIR_FORMER/password" ] && [ ! -e "$PASSWORD_FILE" ]; then
        mv "$DIR_FORMER/password" "$PASSWORD_FILE"
    fi

    # files of the operator, e.g. a certificate with another ending
    for FILE in "$DIR_FORMER"/*; do
        case "${FILE##*/}" in
            mime | settings | domains | auth | state.json | format | password) ;;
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

    if [ -L "$FORMER" ] || [ ! -d "$FORMER" ]; then
        echo "$FORMER is no directory of root: it is not taken over" >&2
        return 0
    fi

    # Moved first, checked then: within /var/lib (root's) nobody but root
    # renames it any more, what is checked is what was taken. Checked before
    # it could be swapped by openvocs between the check and the move.
    mv -T -- "$FORMER" "$DIR_INITIAL"

    if [ -L "$DIR_INITIAL" ] || [ ! -d "$DIR_INITIAL" ] ||
        [ "$(stat -c %u -- "$DIR_INITIAL")" != 0 ]; then
        echo "$FORMER is no directory of root: it is not taken over" >&2
        # back to where it was, or gone (it is none of root's)
        mv -T -n -- "$DIR_INITIAL" "$FORMER" 2> /dev/null || true
        if [ -e "$DIR_INITIAL" ] || [ -L "$DIR_INITIAL" ]; then
            rm -rf --one-file-system -- "$DIR_INITIAL"
        fi
        return 0
    fi

    # closed first, then nothing within is followed: no link is kept
    in_dir "$DIR_INITIAL" chmod 0700 .
    find -P "$DIR_INITIAL" -mindepth 1 -type l -delete
    chown -R -h root:root "$DIR_INITIAL"
}

# config_names DIRECTORY: does the configuration of ov_cc name it as a value?
# ("/" may be written as "\/")
function config_names() {

    local PATTERN="${1//\//\\\\?/}"

    grep -Eq "\"$PATTERN(\\\\?/)?\"" \
        < <(read_file "$DIR_OV_CC/config.json" 2> /dev/null)
}

# Is the DB of ov_cc still where it was up to 4.5.7, within DIR_OV_CC? Its
# configuration names it there, or there is no configuration to tell and a DB
# is there.
function is_former_db() {

    local CONFIG="$DIR_OV_CC/config.json"

    if [ -f "$CONFIG" ] && [ ! -L "$CONFIG" ]; then
        config_names "$DIR_OV_CC"
        return
    fi

    [ -e "$DIR_OV_CC/auth" ] || [ -L "$DIR_OV_CC/auth" ]
}

# leave_db TEXT...: the DB is not moved, and why
function leave_db() {

    printf '%s\n' "$@" >&2
    echo "ov_cc uses the DB at $DIR_OV_CC, which its unit lets it only read:" >&2
    echo "changes of users, roles and loops are NOT saved until it is moved." >&2

    DB_LEFT="yes"
}

# Seconds a command may take which reads what openvocs may change meanwhile:
# it could replace a file by a FIFO after it was checked, whose reader waits
# for ever. (a DB has some MB at most)
READ_TIMEOUT=120

# read_db COMMAND...: run it as openvocs, for READ_TIMEOUT at most
function read_db() {
    ( cd / && as_openvocs timeout -k 5 "$READ_TIMEOUT" "$@" )
}

# plain_db FILE: a file or a directory with files and directories only. A
# link, a FIFO (its reader waits for ever), a socket or a device is none.
function plain_db() {

    local OTHER

    if [ -L "$1" ]; then return 1; fi
    if [ ! -f "$1" ] && [ ! -d "$1" ]; then return 1; fi

    OTHER="$(read_db find -P "$1" ! -type f ! -type d -print -quit \
        2> /dev/null)" || true
    [[ -z "$OTHER" ]]
}

# same_db A B: the same files with the same content
function same_db() {
    plain_db "$1" && plain_db "$2" &&
        read_db diff -r -q --no-dereference -- "$1" "$2" > /dev/null 2>&1
}

# contained_db A B: is each file of A (a file, or a directory) the same in B?
function contained_db() {

    plain_db "$1" && plain_db "$2" || return 1

    if [ -f "$1" ]; then
        read_db cmp -s -- "$1" "$2"
        return
    fi

    # (what find prints, or an error of it: not the same)
    read_db bash -c 'cd -- "$1" &&
        OTHER="$(find -P . -type f ! -exec cmp -s -- {} "$2/{}" \; -print)" &&
        [ -z "$OTHER" ]' contained_db "$1" "$2" 2> /dev/null
}

# there_db DIRECTORY: has it a DB (auth, or the one of a save of ov_cc which
# was interrupted, auth.old.*)?
function there_db() {

    local FILE

    for FILE in "$1/auth" "$1"/auth.old.*; do
        if [ -e "$FILE" ] || [ -L "$FILE" ]; then return 0; fi
    done
    return 1
}

# The names of the files of a DB within DIR_OV_CC, to FORMER_DB. "format" (which
# format the DB is written in) goes along with one, alone it is none: named
# first, so an interrupted removal does not leave it alone.
FORMER_DB=()
function list_former_db() {

    local FILE

    FORMER_DB=()
    for FILE in "$DIR_OV_CC/auth" "$DIR_OV_CC"/auth.old.* \
        "$DIR_OV_CC"/auth.new.* "$DIR_OV_CC/state.json"; do
        if [ -e "$FILE" ] || [ -L "$FILE" ]; then
            FORMER_DB+=("${FILE##*/}")
        fi
    done
    if [ ${#FORMER_DB[@]} -gt 0 ] && [ -f "$DIR_OV_CC/format" ] &&
        [ ! -L "$DIR_OV_CC/format" ]; then
        FORMER_DB=(format "${FORMER_DB[@]}")
    fi
}

# The commands which use the logins of the services of the DB aside (OTHER)
# in the one at DIRECTORY: whatever created them last wrote their passwords
# to DIR_SERVICES as well, which the other DB does not know.
function tell_logins() {

    local OTHER="$1"
    local DIRECTORY="$2"
    local USER

    for USER in "$SERVICES_USER" "$VOCS_USER"; do
        if [ -d "$DIR_DB_OV_CC/auth/$USER" ] &&
            [ -d "$DIR_OV_CC/auth/$USER" ] &&
            ! contained_db "$DIR_DB_OV_CC/auth/$USER" "$DIR_OV_CC/auth/$USER"; then
            echo "    sudo rm -rf $DIRECTORY/auth/$USER"
            echo "    sudo cp -a $OTHER/auth/$USER $DIRECTORY/auth/"
        fi
    done
}

# The files of FORMER_DB for a command, quoted: openvocs may have named them
function former_paths() {

    local NAME

    for NAME in "${FORMER_DB[@]}"; do
        printf ' %q' "$DIR_OV_CC/$NAME"
    done
}

# tell_missing THERE ASIDE USED TARGET: the commands for what the DB at THERE
# has and the one at USED, which is to be used (at TARGET then), has not:
# state.json (the authenticators of the users: 4.6.9 moved it without auth)
# and the logins of the services. THERE is at ASIDE by then.
function tell_missing() {

    local NAME TOLD=""

    for NAME in state.json "auth/$SERVICES_USER" "auth/$VOCS_USER"; do
        if [ -e "$1/$NAME" ] && [ ! -e "$3/$NAME" ]; then
            echo "    sudo cp -a $2/$NAME $(dirname "$4/$NAME")/"
            TOLD="yes"
        fi
    done
    # (of the files copied: without it they are taken for the first format)
    if [[ -n "$TOLD" ]] && [ -e "$1/format" ] && [ ! -e "$3/format" ]; then
        echo "    sudo cp -a $2/format $4/"
    fi
}

# Two DBs which differ, ov_cc uses the former one: what to do
function tell_two_dbs() {

    local OTHER="$DIR_STATE_OV_CC/db.other"

    echo "Neither is changed. Compare them (sudo diff -r) and decide which one"
    echo "to use, ov_cc uses the one at $DIR_OV_CC now."
    echo "To use that one, put the other one aside and run this again:"
    echo "    sudo systemctl stop ov_cc"
    echo "    sudo mv -T $DIR_DB_OV_CC $OTHER"
    tell_missing "$DIR_DB_OV_CC" "$OTHER" "$DIR_OV_CC" "$DIR_OV_CC"
    tell_logins "$OTHER" "$DIR_OV_CC"
    echo "    sudo $DIR_CONFIG/ov_config.sh --service cc"
    echo "    sudo systemctl start ov_cc"
    echo "(state.json has the authenticators of the users, $SERVICES_USER and"
    echo "$VOCS_USER are the logins of the services.)"
    echo "To use the one at $DIR_DB_OV_CC, put the one of $DIR_OV_CC aside:"
    echo "    sudo systemctl stop ov_cc"
    echo "    sudo install -d -m 0700 /root/ov_cc.other"
    echo "    sudo mv$(former_paths) /root/ov_cc.other/"
    tell_missing "$DIR_OV_CC" /root/ov_cc.other "$DIR_DB_OV_CC" "$DIR_DB_OV_CC"
    echo "    sudo $DIR_CONFIG/ov_config.sh --service cc"
    echo "    sudo systemctl start ov_cc"
}

# A DB within DIR_OV_CC though the configuration names DIR_DB_OV_CC, to
# FORMER_DB (empty if there is none). Not if it names another path: that one
# is up to its operator.
function find_former_db() {

    FORMER_DB=()
    if is_former_db || ! config_names "$DIR_DB_OV_CC"; then return 0; fi
    list_former_db
}

# Such a DB is what the move left behind when it was interrupted after the
# configuration was changed: removed if each file of it is in the DB used (it
# has password hashes). Otherwise tell_former_db tells of it.
function finish_former_db() {

    local NAME

    find_former_db
    [ ${#FORMER_DB[@]} -gt 0 ] || return 0

    for NAME in "${FORMER_DB[@]}"; do
        # (no data of the DB: ov_cc may have written it anew)
        [ "$NAME" != format ] || continue
        contained_db "$DIR_OV_CC/$NAME" "$DIR_DB_OV_CC/$NAME" || return 0
    done

    if remove_former_db; then
        echo "What was left of the DB of ov_cc at $DIR_OV_CC is removed, all of"
        echo "it is at $DIR_DB_OV_CC, which ov_cc uses."
    fi
}

# One which is not the same may be the real one: 4.6.9, run with another name
# after it had not moved the DB, wrote a configuration which names DIR_DB_OV_CC
# with a new, nearly empty DB. Told at each run, nothing is merged or replaced.
# (at the end: this run may have created the logins of the services anew)
function tell_former_db() {

    local NAME
    local OTHER="$DIR_STATE_OV_CC/db.other"

    find_former_db
    [ ${#FORMER_DB[@]} -gt 0 ] || return 0

    {
        echo ""
        echo "WARNING: there is another DB of ov_cc (users, roles, loops, password"
        echo "hashes), which it does not use:"
        for NAME in "${FORMER_DB[@]}"; do
            printf '    %q\n' "$DIR_OV_CC/$NAME"
        done
        echo "Its configuration names $DIR_DB_OV_CC. Neither is changed."
        echo "Compare them (sudo diff -r). If your users and loops are missing at"
        echo "ov_cc, they are in the other one, to use it:"
        echo "    sudo systemctl stop ov_cc"
        echo "    sudo mv -T $DIR_DB_OV_CC $OTHER"
        echo "    sudo install -d -m 0700 $DIR_DB_OV_CC"
        echo "    sudo mv$(former_paths) $DIR_DB_OV_CC/"
        tell_missing "$DIR_DB_OV_CC" "$OTHER" "$DIR_OV_CC" "$DIR_DB_OV_CC"
        tell_logins "$OTHER" "$DIR_DB_OV_CC"
        echo "    sudo chown -R openvocs:openvocs $DIR_DB_OV_CC"
        echo "    sudo chmod -R go-rwx $DIR_DB_OV_CC"
        echo "    sudo systemctl start ov_cc"
        echo "(state.json has the authenticators of the users, $SERVICES_USER and"
        echo "$VOCS_USER are the logins of the services.)"
        echo "If you do not need it, remove it:"
        echo "    sudo rm -r$(former_paths)"
        echo ""
    } >&2
}

# Remove FORMER_DB from DIR_OV_CC
function remove_former_db() {

    local NAME RESULT=0

    for NAME in ${FORMER_DB[@]+"${FORMER_DB[@]}"}; do
        if ! in_dir "$DIR_OV_CC" rm -rf --one-file-system -- "./$NAME"; then
            echo "$DIR_OV_CC/$NAME is not used any more, remove it" >&2
            RESULT=1
        fi
    done
    return "$RESULT"
}

# sync_db NAMES...: these of DIR_DB_OV_CC, all below and the directories above
# are on the disk once this returns. (sync opens a FIFO without waiting. A
# directory some file systems cannot sync: all of them then)
function sync_db() {

    local FILES=("${@/#/$DIR_DB_OV_CC/}")
    local DIR

    if [ ${#FILES[@]} -gt 0 ]; then
        read_db find -P "${FILES[@]}" -type f -exec sync -- {} + || return 1
        read_db find -P "${FILES[@]}" -type d -exec sync -- {} + 2> /dev/null ||
            sync
    fi
    for DIR in "$DIR_DB_OV_CC" "$DIR_STATE_OV_CC" "$DIR_STATE"; do
        in_dir "$DIR" sync -- . 2> /dev/null || sync
    done
}

# Up to version 4.5.7 the DB of ov_cc was within its configuration directory,
# which ov_cc had to be able to write to (see DIR_DB_OV_CC): it is moved, and
# the configuration of ov_cc which names it is changed. Only the one of the
# packages (db/path /etc/openvocs/ov_cc): another one is left to its operator.
#
# All of it is moved or nothing: it is copied next to its new place and
# compared, renamed and written to the disk, then the configuration is changed
# (put_file, on the disk as well), and only then the former one is removed. Up
# to that ov_cc finds it where its configuration says, also after a power loss.
# What is at the new place already is never replaced: a file which is
# only there is kept (4.6.9 moved state.json and left auth, if the package of
# another service had made auth root's before), one which is the same is not
# copied, one which differs stops the move. But for "format", which has no data:
# the one of the DB which is moved (its auth) is taken, else the one there stays.
#
# Both directories may be of openvocs, which may have put links there (ov_cc of
# 4.5.7 wrote to both): the DB is read and written as openvocs (which may read
# one of root:openvocs as well, so its owner does not matter), root only
# writes to DIR_INITIAL and the configuration (put_file), and removes names
# within DIR_OV_CC (rm follows no link).
function move_db_of_ov_cc() {

    is_former_db || return 0

    local CONFIG="$DIR_OV_CC/config.json"
    local INITIAL="$DIR_INITIAL/${CONFIG//\//_}"
    local BACKUP="$DIR_INITIAL/backup"
    local STAGE="$DIR_DB_OV_CC/.ov_config.move"
    local S='\\?/'
    local FORMER="${S}etc${S}openvocs${S}ov_cc"
    local FILE NAME FAILED=""
    local COPIES=() PLACED=() FORMAT=""

    # up to the change of the configuration, however this ends (clean_up
    # leaves its owners as they are then)
    DB_LEFT="yes"

    if [ -L "$CONFIG" ] || { [ -e "$CONFIG" ] && [ ! -f "$CONFIG" ]; }; then
        leave_db "The DB of ov_cc is not moved: $CONFIG is a link, or no file."
        return 0
    fi

    if ! stop_ov_cc; then
        leave_db "The DB of ov_cc is not moved:" \
            "ov_cc.service could not be stopped."
        return 0
    fi

    if ! ( umask 077; make_dir "$BACKUP" ); then
        leave_db "The DB of ov_cc is not moved: $BACKUP could not be created."
        return 0
    fi

    # (a link of somebody else there, which openvocs may not follow, fails
    # here already: told as below, not an error of this script)
    if ! as_openvocs mkdir -p -m 0700 "$DIR_STATE_OV_CC" "$DIR_DB_OV_CC" ||
        ! in_dir "$DIR_DB_OV_CC" true || ! in_dir "$DIR_OV_CC" true; then
        leave_db \
            "The DB of ov_cc is not moved, one of these is a link (or openvocs" \
            "may not create it):" "    $DIR_OV_CC $DIR_DB_OV_CC" \
            "Check them, and run this again."
        return 0
    fi

    list_former_db
    for NAME in ${FORMER_DB[@]+"${FORMER_DB[@]}"}; do

        FILE="$DIR_OV_CC/$NAME"

        if [ -L "$FILE" ]; then
            leave_db "The DB of ov_cc is not moved: $FILE is a link." \
                "Put the file itself there, and run this again."
            return 0
        fi

        if ! plain_db "$FILE"; then
            leave_db "The DB of ov_cc is not moved: $FILE has something else" \
                "than files and directories (a link, a FIFO):" \
                "    sudo find $FILE ! -type f ! -type d" \
                "Remove it, and run this again."
            return 0
        fi

        if [ ! -e "$DIR_DB_OV_CC/$NAME" ] && [ ! -L "$DIR_DB_OV_CC/$NAME" ]; then
            COPIES+=("$NAME")
            if [ "$NAME" = auth ] && [[ -n "$FORMAT" ]]; then
                COPIES+=(format)
            fi
        elif [ "$NAME" = format ] && [ -f "$DIR_DB_OV_CC/format" ] &&
            [ ! -L "$DIR_DB_OV_CC/format" ]; then
            if ! same_db "$FILE" "$DIR_DB_OV_CC/format"; then FORMAT="differs"; fi
        elif ! same_db "$FILE" "$DIR_DB_OV_CC/$NAME"; then
            FAILED="$FILE and $DIR_DB_OV_CC/$NAME"
        fi
    done

    # (auth.old.* without auth: a DB as well, ov_cc would remove it next to
    # the auth at the new place)
    if [[ -z "$FAILED" ]] && [ ! -e "$DIR_OV_CC/auth" ] &&
        there_db "$DIR_OV_CC" && [ -e "$DIR_DB_OV_CC/auth" ]; then
        FAILED="$DIR_OV_CC/auth.old.* and $DIR_DB_OV_CC/auth"
    fi

    if [[ -n "$FAILED" ]]; then
        leave_db \
            "The DB of ov_cc is not moved, there are two which differ:" \
            "    $FAILED" "$(tell_two_dbs)"
        return 0
    fi

    # as openvocs: a link of openvocs leads it only where it may write itself
    as_openvocs rm -rf -- "$STAGE" || true
    if [ ${#COPIES[@]} -gt 0 ]; then
        as_openvocs mkdir -m 0700 -- "$STAGE" || FAILED="yes"
    fi
    for NAME in ${COPIES[@]+"${COPIES[@]}"}; do
        [[ -z "$FAILED" ]] || break
        read_db cp -a -T -- "$DIR_OV_CC/$NAME" "$STAGE/$NAME" &&
            same_db "$DIR_OV_CC/$NAME" "$STAGE/$NAME" || FAILED="yes"
    done
    for NAME in ${COPIES[@]+"${COPIES[@]}"}; do
        [[ -z "$FAILED" ]] || break
        if [ "$NAME" = format ] && [[ -n "$FORMAT" ]]; then
            as_openvocs rm -f -- "$DIR_DB_OV_CC/format" || FAILED="yes"
        fi
        # (mv -n tells no failure if there is one meanwhile)
        if as_openvocs mv -T -n -- "$STAGE/$NAME" "$DIR_DB_OV_CC/$NAME" &&
            [ ! -e "$STAGE/$NAME" ]; then
            PLACED+=("$NAME")
        else
            FAILED="yes"
        fi
    done
    as_openvocs rm -rf -- "$STAGE" || true

    # what 4.6.9 moved may be of root still
    if [[ -z "$FAILED" ]] && id -u openvocs > /dev/null 2>&1; then
        find -P "$DIR_DB_OV_CC" ! -user openvocs -print0 |
            while IFS= read -r -d '' FILE; do
                chown_name openvocs:openvocs "$FILE"
            done || true
        protect_json "$DIR_DB_OV_CC"
    fi

    # (also what was there: a run interrupted before may have copied it)
    if [[ -z "$FAILED" ]]; then
        sync_db ${FORMER_DB[@]+"${FORMER_DB[@]}"} || FAILED="yes"
    fi

    # the path of the DB only, not the ones below DIR_OV_CC (domains)
    for FILE in "$CONFIG" "$INITIAL"; do

        [[ -z "$FAILED" ]] || break
        if [ ! -f "$FILE" ] || [ -L "$FILE" ]; then continue; fi

        # read once, without following a link: what is compared, kept and
        # changed is the same (the directory may still be of openvocs)
        if ! read_file "$FILE" > "$WORK/former" ||
            ! sed -E -e "s#\"$FORMER($S)?\"#\"$DIR_DB_OV_CC\"#g" \
                "$WORK/former" > "$WORK/moved"; then
            if [ "$FILE" = "$CONFIG" ]; then FAILED="yes"; fi
            continue
        fi

        if ! cmp -s "$WORK/moved" "$WORK/former"; then
            # (a file there is replaced, not written through)
            if ! put_file "$WORK/former" "$BACKUP/${FILE//\//_}.4.5.7" 0600 ||
                ! put_file "$WORK/moved" "$FILE" 0640; then
                if [ "$FILE" = "$CONFIG" ]; then FAILED="yes"; fi
            fi
        fi
    done

    if [[ -n "$FAILED" ]]; then
        # only the copies of this run, what they were made of is untouched
        for NAME in ${PLACED[@]+"${PLACED[@]}"}; do
            as_openvocs rm -rf -- "${DIR_DB_OV_CC:?}/$NAME" || true
        done
        leave_db "The DB of ov_cc is not moved: it could not be" \
            "copied to $DIR_DB_OV_CC (see above), nothing is changed." \
            "Run this again once that is solved:" \
            "    sudo $DIR_CONFIG/ov_config.sh --service cc"
        return 0
    fi

    # the configuration names the new place: the former one is not used any more
    DB_LEFT=""
    remove_former_db || true

    # the configuration is of root from now on, see protect_config
    protect_config

    echo "The DB of ov_cc was moved from $DIR_OV_CC to $DIR_DB_OV_CC, which"
    echo "$CONFIG names now. The former configuration is at $BACKUP."
}

# is_example_password USER HASH SALT WORKFACTOR BLOCKSIZE PARALLEL: is the
# password of this record the name of USER, as in the example DB? Not only the
# record of the example: ov_cc replaces it by one of today's parameters when
# the user logs in. (the defaults are those of ov_password.c)
function is_example_password() {

    local USER="$1" HASH="$2" SALT="$3"
    local N="${4:-1024}" R="$5" P="$6"
    local LENGTH OPTIONS

    if [[ "$USER" == "admin" ]] && [[ "$HASH" == "$EXAMPLE_HASH" ]]; then
        return 0
    fi

    # (base64, numbers: from a file openvocs may write)
    [[ "$HASH" =~ ^[A-Za-z0-9+/]+=*$ ]] && [[ "$SALT" =~ ^[A-Za-z0-9+/]+=*$ ]] &&
        [[ "$N$R$P" =~ ^[0-9]+$ ]] && [ "${#N}" -le 8 ] || return 1

    LENGTH="$(base64 -d <<< "$HASH" 2> /dev/null | wc -c)" || return 1
    SALT="$(base64 -d <<< "$SALT" 2> /dev/null | od -An -v -tx1 |
        tr -d ' \n')" || return 1

    if [[ -n "${R#0}" ]] || [[ -n "${P#0}" ]]; then
        if [ "${#R}" -gt 4 ] || [ "${#P}" -gt 2 ]; then return 1; fi
        OPTIONS=(-kdfopt "n:$N" -kdfopt "r:${R:-8}" -kdfopt "p:${P:-16}"
            -kdfopt maxmem_bytes:268435456 SCRYPT)
    else
        OPTIONS=(-kdfopt digest:SHA3-512 -kdfopt "iter:$N" PBKDF2)
    fi

    [[ "$(timeout 60 openssl kdf -binary -keylen "$LENGTH" \
        -kdfopt "pass:$USER" -kdfopt "hexsalt:$SALT" "${OPTIONS[@]}" \
        2> /dev/null | base64 -w 0)" == "$HASH" ]]
}

# The admins with the password of the example DB (their name, which is public)
# in the DB at each DIRECTORY, to EXAMPLE_ADMINS as "USER HASH FILE": admin,
# and an example user (user1 ... user10) which is one of control/admins. The
# other example users are meant to have it, it is told at the end.
EXAMPLE_ADMINS=()
function find_example_admins() {

    local DIRECTORY FILE LINE
    local HASH SALT N R P USER
    local ADMINS=" admin "

    EXAMPLE_ADMINS=()

    while IFS= read -r LINE; do
        case "$LINE" in
            'admin|'*) ADMINS+="${LINE#*|} " ;;
        esac
    done < <(read_file "$DIR_OV_CC/config.json" 2> /dev/null | json_passwords)

    for DIRECTORY in "$@"; do
        for FILE in "$DIRECTORY"/auth/localhost/config.json \
            "$DIRECTORY"/auth/localhost/*/config.json; do

            [ -s "$FILE" ] || continue

            while IFS='|' read -r HASH SALT N R P USER; do
                [[ "$USER" =~ ^(admin|user([1-9]|10))$ ]] || continue
                [[ "$ADMINS" == *" $USER "* ]] || continue
                if is_example_password "$USER" "$HASH" "$SALT" "$N" "$R" "$P"; then
                    EXAMPLE_ADMINS+=("$USER $HASH $FILE")
                fi
            done < <(read_file "$FILE" 2> /dev/null | json_passwords)
        done
    done
}

# (this one and protect_config are defined before move_db_of_ov_cc runs, which
# calls them)
# The JSON files of DIRS are readable by their owner only (the password hashes
# of the packages are readable by everybody). chmod follows a link: as
# openvocs, which owns them, if there is that user.
function protect_json() {

    local AS=()

    if id -u openvocs > /dev/null 2>&1; then
        AS=(setpriv --reuid=openvocs --regid=openvocs --clear-groups --)
    fi

    (cd / && "${AS[@]}" find -P "$@" -type f \
        \( -name '*.json' -o -name '*.json.damaged-*' \) \
        -exec chmod 0600 {} +) 2> /dev/null || true
}

# /etc/openvocs is of root, the group openvocs reads it: the services read
# their configuration, none writes to it (ProtectSystem=strict). The directory
# itself is 0755 (see the postinst of openvocs-common), this script 0755 of
# root. Each entry below it is changed by chown -R -h, which follows no link,
# as a name within that directory of root (up to 4.5.7 openvocs could create
# entries in it, they are taken over). chmod only on what is of root by then,
# which openvocs cannot replace by a link.
function protect_config() {

    local SCRIPT="$DIR_CONFIG/ov_config.sh"

    id -u openvocs > /dev/null 2>&1 || return 0
    [ -d "$DIR_CONFIG" ] && [ ! -L "$DIR_CONFIG" ] || return 0

    # The DB of 4.5.7 which is not moved (yet) is still within DIR_OV_CC: left
    # as it is until move_db_of_ov_cc moves it. Neither
    # chown nor chmod goes into it: an entry of root there is changed by its
    # path, which openvocs could replace by a link (chmod follows it).
    local SKIP=() PRUNE=()
    if [[ -n "$DB_LEFT" ]]; then
        SKIP=(! -path "$DIR_OV_CC")
        PRUNE=(-path "$DIR_OV_CC" -prune -o)
    fi

    find -P "$DIR_CONFIG" -mindepth 1 -maxdepth 1 ! -path "$SCRIPT" \
        ${SKIP[@]+"${SKIP[@]}"} -exec chown -R -h root:openvocs {} +

    # Lock directories down top-down (pre-order, one directory at a time) so
    # each parent loses group write before its children are touched.
    find -P "$DIR_CONFIG" -mindepth 1 ${PRUNE[@]+"${PRUNE[@]}"} \
        -path "$SCRIPT" -prune -o -user root -type d -exec chmod 0750 {} ';'

    find -P "$DIR_CONFIG" -mindepth 1 ${PRUNE[@]+"${PRUNE[@]}"} \
        -path "$SCRIPT" -prune -o -user root -type f \
        -exec chmod g+r,g-wx,o-rwx {} +
}

if [[ -n "$CHECK" ]]; then
    find_former_db || true
    find_example_admins "$DIR_DB_OV_CC" || true
    if [ ${#FORMER_DB[@]} -gt 0 ] || [ ${#EXAMPLE_ADMINS[@]} -gt 0 ]; then
        exit 3
    fi
    exit 0
fi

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

# (--service as well: the package of ov_cc runs it for an update. Those of the
# other services leave the DB alone: up to 4.6.9 one which ran before made it
# root's, and ov_cc could neither move nor save it)
if [[ "${SERVICE:-cc}" == "cc" ]]; then
    move_db_of_ov_cc
elif is_former_db; then
    DB_LEFT="yes"
    echo "The DB of ov_cc is at $DIR_OV_CC still, which is left as it is:"
    echo "the package of ov_cc moves it, or $DIR_CONFIG/ov_config.sh --service cc."
fi

# (a package of another service leaves the DB alone)
if [[ "${SERVICE:-cc}" == "cc" ]]; then
    finish_former_db
fi

# the DB ov_cc uses: a new configuration of it names this one
DB_USED="$DIR_DB_OV_CC"
if [[ -n "$DB_LEFT" ]]; then
    DB_USED="$DIR_OV_CC"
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
elif grep -qF "\"name\":\"$IP\"" \
    < <(read_file "$DIR_DOMAINS/domain.json" 2> /dev/null); then
    SAME_PARAMETERS="yes"
fi

#-------------------------------------------------------------------------------

function generate_config_domain() {

    make_dir "$DIR_DOMAINS"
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
# ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge,
# ov_cc_interconnect), the same for each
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

    make_dir "$DIR_OV_CC/domains" "$DIR_STATE_OV_CC"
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
    "path" : "$DB_USED",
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
      },
      "merge" :
      {
        "socket" :
        {
          "host" : "$MERGE_HOST",
          "port" : $MERGE_PORT,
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
  "merge" :
  {
    "$SERVICES_NAME" :
    {
      "merge" :
      {
        "socket" :
        {
          "host" : "$MERGE_HOST",
          "port" : $MERGE_PORT,
          "type" : "TCP"
        },
        "login" :
        {
          "path" : "$PASSWORD_FILE"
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

    # not into a DB which is not used: it would stop the move of the one which
    # is (its users are there, or created by the run which moves it)
    if [[ -n "$DB_LEFT" ]]; then
        if [ ! -s "$FILE" ]; then
            echo "$NAME is not created before the DB of ov_cc is moved" >&2
        fi
        return
    fi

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
    make_dir "$DOMAIN_DIR"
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

    for DOMAIN in "$DB_USED/auth"/*; do
        case "${DOMAIN##*/}" in
            "$SERVICES_USER" | "$VOCS_USER" | '*') ;;
            *) return 0 ;;
        esac
    done

    (cd "$EXAMPLE_DB" && find . -type f -print0) |
        while IFS= read -r -d '' FILE; do
            FILE="${FILE#./}"
            ( umask 077; make_dir "$(dirname "$DIR_DB_OV_CC/auth/$FILE")" )
            put_file "$EXAMPLE_DB/$FILE" "$DIR_DB_OV_CC/auth/$FILE" 0600
        done
}

#-------------------------------------------------------------------------------

function admin_password_file() {
    if [[ "$1" == "admin" ]]; then
        echo "$ADMIN_PASSWORD_FILE"
    else
        echo "$ADMIN_PASSWORD_FILE.$1"
    fi
}

# The user admin of the packages has the password admin, which is public: it
# gets a random one. Not if it has another one already. By each run, not only
# the first one: up to 4.6.10 the installation within a chroot left it.
function generate_admin_password() {

    local ENTRY USER HASH FILE OWNER PASSWORD JSON NEW
    local FOUND=() DONE=" "

    # a DB which is not moved is not changed
    if [[ -n "$DB_LEFT" ]]; then
        find_example_admins "$DIR_OV_CC"
        if [ ${#EXAMPLE_ADMINS[@]} -gt 0 ]; then
            ADMIN_PASSWORD_KEPT="the DB of ov_cc is not moved, see above"
        fi
        return
    fi

    find_example_admins "$DIR_DB_OV_CC"
    if [ ${#EXAMPLE_ADMINS[@]} -gt 0 ]; then
        # it has the DB in memory, and would write it back
        if ! stop_ov_cc; then
            ADMIN_PASSWORD_KEPT="ov_cc.service could not be stopped"
            return
        fi
        # (once more: what it wrote when it ended)
        find_example_admins "$DIR_DB_OV_CC"
        FOUND=(${EXAMPLE_ADMINS[@]+"${EXAMPLE_ADMINS[@]}"})
    fi

    # The one of ov_cc_vocs is a copy it gets from ov_cc. While it runs, it is
    # not stopped (its users would be cut off): it gets the new password from
    # ov_cc, if that is the one of this host.
    find_example_admins "$DIR_STATE_VOCS"
    if [ ${#EXAMPLE_ADMINS[@]} -gt 0 ]; then
        if ! unit_runs ov_cc_vocs.service; then
            FOUND+=("${EXAMPLE_ADMINS[@]}")
        elif [ ${#FOUND[@]} -eq 0 ]; then
            ADMIN_PASSWORD_KEPT="ov_cc_vocs runs with it"
        fi
    fi

    for ENTRY in ${FOUND[@]+"${FOUND[@]}"}; do

        USER="${ENTRY%% *}"
        [[ "$DONE" != *" $USER "* ]] || continue
        DONE+="$USER "

        PASSWORD="$(head -c 15 /dev/urandom | base64)"
        JSON="$(ov_password <<< "$PASSWORD" | tail -n 1)"
        if [[ "$JSON" != "{"*'"hash"'*"}" ]]; then
            echo "ov_password created no hash for the user $USER" >&2
            exit 1
        fi

        # The output of a package ends up in the logs of apt and zypper: there
        # it is in a file of root only. Before it is set: nobody knows it
        # otherwise if this ends in between.
        if [[ -n "$SERVICE" ]]; then
            ( umask 077; make_dir "$DIR_INITIAL" )
            in_dir "$DIR_INITIAL" chown root:root .
            in_dir "$DIR_INITIAL" chmod 0700 .
            echo "$PASSWORD" > "$WORK/admin_password"
            put_file "$WORK/admin_password" "$(admin_password_file "$USER")" 0600
        fi

        # each file which has it (the new one gets the owner of the former one)
        for FILE in "${FOUND[@]}"; do
            [[ "${FILE%% *}" == "$USER" ]] || continue
            FILE="${FILE#* }"
            HASH="${FILE%% *}"
            FILE="${FILE#* }"
            OWNER="$(stat -c %u:%g -- "$FILE")"
            # (printf of bash fails if it is not written as a whole, not each
            # awk does)
            NEW="$(read_file "$FILE" | json_passwords "$USER" "$HASH" "$JSON")"
            printf '%s\n' "$NEW" > "$WORK/admin"
            put_file "$WORK/admin" "$FILE" 0600
            chown_name "$OWNER" "$FILE"
        done

        ADMIN_PASSWORDS+=("$USER $PASSWORD")
    done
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
    # protect_config), the state and the logs are theirs. The DB of 4.5.7
    # left within DIR_OV_CC (of openvocs) is not touched, as by
    # protect_config: chmod by a name within it could follow a link.
    comm -z -13 "$WORK/before" "$WORK/after" |
        while IFS= read -r -d '' FILE; do
            if [[ -n "$DB_LEFT" ]]; then
                case "$FILE" in
                    "$DIR_OV_CC" | "$DIR_OV_CC"/*) continue ;;
                esac
            fi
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
                *) chown_name openvocs:openvocs "$FILE" ;;
            esac
        done

    if [[ "$SERVICE" == "cc" ]]; then
        protect_json "$DIR_DB_OV_CC/auth"
    fi
}

function fix_ownership() {

    if [[ -n "$SERVICE" ]]; then
        if id -u openvocs >/dev/null 2>&1; then
            # Take ownership and strip group write under /etc/openvocs BEFORE
            # per-file chmod in fix_ownership_service (4.5.7 upgrade safety)
            protect_config
            fix_ownership_service
        fi
        return 0
    fi

    local SCRIPT="$DIR_CONFIG/ov_config.sh"

    if id -u openvocs >/dev/null 2>&1; then
        # Root runs this script: the services must neither change nor replace it.
        # (up to 4.5.7 the group openvocs wrote to the directory, 1775: nobody
        # but root does any more)
        if [ -d "$DIR_CONFIG" ] && [ ! -L "$DIR_CONFIG" ]; then
            chown -h root:openvocs "$DIR_CONFIG"
            chmod 0755 "$DIR_CONFIG"
        fi
        if [ -f "$SCRIPT" ] && [ ! -L "$SCRIPT" ]; then
            chown -h root:root "$SCRIPT"
            [ -L "$SCRIPT" ] || chmod 0755 "$SCRIPT"
        fi

        # what only this script uses, see DIR_INITIAL
        if [ -d "$DIR_INITIAL" ] && [ ! -L "$DIR_INITIAL" ]; then
            chown -R -h root:root "$DIR_INITIAL"
            in_dir "$DIR_INITIAL" chmod 0700 .
        fi

        protect_config

        # Each entry directly below DIR_STATE, by chown -R -h: it follows no
        # link, and opens what is below by the directory it is in (a path of
        # several names, which find would hand over, could be redirected by
        # a directory swapped for a link meanwhile). DIR_STATE and DIR_LOG
        # may be links of root (see real_dir, and the postinst of
        # openvocs-common): what they lead to.
        local STATE LOGS
        STATE="$(real_dir "$DIR_STATE")"
        LOGS="$(real_dir "$DIR_LOG")"
        if [ -d "$STATE" ] && [ ! -L "$STATE" ]; then
            chown -h openvocs:openvocs "$STATE"
            find -P "$STATE" -mindepth 1 -maxdepth 1 \
                -exec chown -R -h openvocs:openvocs {} +
        fi
        if [ -d "$LOGS" ] && [ ! -L "$LOGS" ]; then
            chown -R -h openvocs:openvocs "$LOGS"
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

make_dir "$DIR_CERTIFICATE" "$DIR_STATE/sessions" "$DIR_STATE_VOCS" "$DIR_LOG"
in_dir "$DIR_STATE/sessions" chmod 0700 .
# InaccessiblePaths=- of ov_cc_vocs skips a path which is missing: it would
# create it then (its ReadWritePaths). Those of ov_cc are there before.
( umask 077; make_dir "$DIR_STATE/license" "$DIR_STATE/recorder" \
    "$DIR_STATE/recordings" "$DIR_LOG/messages" )
in_dir "$DIR_STATE/license" chmod 0700 .
in_dir "$DIR_STATE/recorder" chmod 0700 .
in_dir "$DIR_STATE/recordings" chmod 0700 .
in_dir "$DIR_LOG/messages" chmod 0700 .
in_dir "$DIR_STATE_VOCS" chmod 0700 .
make_dir "$DIR_OV_CC" "$DIR_SERVICES"
( umask 077; make_dir "$DIR_STATE_OV_CC" "$DIR_DB_OV_CC" )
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
    mixer | vad | merge | interconnect | daemon)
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
    tell_former_db
fi

cd "$CWD"

echo ""
echo "!!! NOTE !!!"
echo ""
if [[ "${SERVICE:-all}" =~ ^(mixer|vad|merge|interconnect|daemon)$ ]]; then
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
for ADMIN in ${ADMIN_PASSWORDS[@]+"${ADMIN_PASSWORDS[@]}"}; do
    if [[ -n "$SERVICE" ]]; then
        FILE="$(admin_password_file "${ADMIN%% *}")"
        echo "The user ${ADMIN%% *} has a new password. It is in $FILE,"
        echo "readable by root only. Read it, then remove the file:"
        echo ""
        echo "    sudo cat $FILE"
        echo "    sudo rm $FILE"
    else
        echo "The user ${ADMIN%% *} has a new password, it is shown only here:"
        echo ""
        echo "    ${ADMIN#* }"
    fi
    echo ""
done
if [[ -n "$ADMIN_PASSWORD_KEPT" ]]; then
    echo "WARNING: the password of the user admin is admin, which everybody knows."
    echo "It is not changed: $ADMIN_PASSWORD_KEPT."
    echo "Change it at ov_cc, or solve that and run this again."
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
# a configuration of ov_cc of 4.6.3 or before which was kept (see
# ov_config_service.sh): nobody is an admin of the control with it
if [[ "${SERVICE:-cc}" == "cc" ]] && [ -f "$DIR_OV_CC/config.json" ] &&
    ! has_admins < <(read_file "$DIR_OV_CC/config.json" 2> /dev/null); then
    echo ""
    echo "WARNING: $DIR_OV_CC/config.json is kept and has no control/admins:"
    echo "nobody is an admin of the control (since 4.6.4 the admins of the domains"
    echo "are none). Add them to \"control\", e.g. \"admins\" : [ \"admin\" ], and"
    echo "restart ov_cc: sudo systemctl restart ov_cc"
fi
if is_ip_address "$IP"; then
    echo ""
    echo "WARNING: $IP is an IP address. Nobody is able to log in at ov_cc with it:"
    echo "browsers refuse the second factor (WebAuthn) at an IP address. Run this"
    echo "again with the name of this server, which has to resolve to its network"
    echo "address."
fi
# Installers write "127.0.1.1 <name>" to /etc/hosts (Debian, Ubuntu): the web
# servers and the ICE proxy, which listen at this name, are at this host only then
case "${SERVICE:-cc}" in
    cc | vocs | ice_proxy)
        LOOPBACK="$(loopback_of "$IP")"
        if [ -n "$LOOPBACK" ] && ! is_ip_address "$IP"; then
            echo ""
            echo "WARNING: $IP is $LOOPBACK at this host, an address nobody else"
            echo "reaches: no web page, no login and no audio from other hosts. Enter the"
            echo "network address of this server for $IP in /etc/hosts (instead of"
            echo "$LOOPBACK, which installers write there) or in the DNS, then restart the"
            echo "services: sudo systemctl restart openvocs.target"
        fi
        ;;
esac
echo ""
