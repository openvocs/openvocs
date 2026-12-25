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
#       Installs the packages of a former release, updates them to the ones just
#       built, goes back to the former ones, and updates again: with real packages,
#       by apt or zypper. After each step:
#
#       - all services start as the user openvocs and find each other: ov_cc, vocs,
#         ICE proxy, mixer, voice detection and merge service register, the vocs
#         has the users
#       - a user who was added with the former release logs in at the vocs, one who
#         was added after the update as well: the DB is used and kept
#       - the configuration the operator changed is as it was
#       - ov_cc_log reads the log store
#       - a backup made as docs/Installation.md tells is restored (once)
#
#       Then the same with the next release of scripts/ci_former_releases.txt.
#       There is no systemd in a container: the units are not started, the
#       services get their command, user and capability from here.
#
#       scripts/ci_update_test.sh DIRECTORY [VERSION...]
#
#       DIRECTORY       has the new packages: dist/<distribution>
#
#       For a container, which is thrown away (CI=true): it installs and removes
#       packages, and removes /etc/openvocs, /var/lib/openvocs ...
#
#       ------------------------------------------------------------------------

set -u

if [ "${CI:-}" != "true" ]; then
    echo "$0 changes the packages of the system: only with CI=true"
    exit 1
fi

cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1

NEW="${1:-}"
shift
VERSIONS=("$@")
if [ "${#VERSIONS[@]}" -eq 0 ]; then
    mapfile -t VERSIONS < <(awk '/^[0-9].* update/ { print $1 }' \
        scripts/ci_former_releases.txt)
fi
if [ "${#VERSIONS[@]}" -eq 0 ]; then
    echo "$0: no release to update from in scripts/ci_former_releases.txt" >&2
    exit 1
fi

if command -v dpkg-deb > /dev/null 2>&1; then type=deb; else type=rpm; fi
if ! compgen -G "$NEW/openvocs*.$type" > /dev/null; then
    echo "$0: no packages in '$NEW'" >&2
    exit 1
fi
NEW="$(cd "$NEW" && pwd)"

NAME=update.test
WORK="$(mktemp -d)"
chmod 0755 "$WORK"
failed=0
STEP=""
PIDS=()
DB_CHANGED=0
# do the services of these sources write files "format"?
FORMATS=0
[ ! -e src/lib/ov_vocs_db/include/ov_disk_format.h ] || FORMATS=1

#-------------------------------------------------------------------------------

function check() {

    local WHAT="$1"
    shift

    if "$@"; then
        echo "[UPDATE ] $STEP: ok: $WHAT"
    else
        echo "[UPDATE ] $STEP: FAILED: $WHAT"
        failed=1
    fi
}

# install_from DIRECTORY: its packages, newer or older than the ones installed
function install_from() {

    local RC=0

    if [ "$type" = deb ]; then
        # (as an operator does who keeps the changed files of the packages)
        DEBIAN_FRONTEND=noninteractive apt-get install -y -qq \
            --no-install-recommends --allow-downgrades \
            -o Dpkg::Options::=--force-confold "$1"/openvocs*.deb \
            > "$WORK/install.log" 2>&1 || RC=1
    else
        # signed ones need the key (--allow-unsigned-rpm: only those without)
        if [ -s "$1/openvocs-archive-keyring.asc" ]; then
            rpm --import "$1/openvocs-archive-keyring.asc" || return 1
        fi
        zypper --non-interactive install --allow-unsigned-rpm --oldpackage \
            --no-recommends --force-resolution "$1"/openvocs*.rpm \
            > "$WORK/install.log" 2>&1 || RC=1
    fi
    [ "$RC" = 0 ] || tail -n 40 "$WORK/install.log"
    return "$RC"
}

function installed_version() {
    if [ "$type" = deb ]; then
        dpkg-query -W -f '${Version}' openvocs-common 2> /dev/null
    else
        rpm -q --qf '%{VERSION}-%{RELEASE}' openvocs-common 2> /dev/null
    fi
}

# all packages openvocs* of the same version
function one_version() {
    local COUNT
    if [ "$type" = deb ]; then
        COUNT="$(dpkg-query -W -f '${db:Status-Abbrev} ${Version}\n' 'openvocs*' |
            grep '^ii' | sort -u | wc -l)"
    else
        COUNT="$(rpm -qa --qf '%{VERSION}-%{RELEASE}\n' 'openvocs*' | sort -u |
            wc -l)"
    fi
    [ "$COUNT" = 1 ]
}

# nothing of openvocs is left on this system
function remove_all() {
    if [ "$type" = deb ]; then
        DEBIAN_FRONTEND=noninteractive apt-get purge -y -qq 'openvocs*' \
            > /dev/null 2>&1 || true
    else
        rpm -qa 'openvocs*' | xargs -r rpm -e > /dev/null 2>&1 || true
    fi
    rm -rf /etc/openvocs /var/lib/openvocs /var/lib/openvocs-config \
        /var/log/openvocs /srv/openvocs
}

#-------------------------------------------------------------------------------

# shellcheck disable=SC2054  # (the commas are of setpriv)
AS_SERVICE=(setpriv --reuid=openvocs --regid=openvocs --init-groups
    --inh-caps=-all,+net_bind_service --ambient-caps=-all,+net_bind_service
    --bounding-set=-all,+net_bind_service env -C /)

# start COMMAND CONFIG: as the unit does
function start() {
    "${AS_SERVICE[@]}" "/usr/bin/$1" -c "$2" > "$WORK/$1.log" 2>&1 &
    PIDS+=("$!")
}

# wait_for TEXT LOG: 60 seconds at most
function wait_for() {
    local _
    for _ in $(seq 240); do
        ! grep -qF -- "$1" "$WORK/$2.log" || return 0
        sleep 0.25
    done
    tail -n 15 "$WORK/$2.log"
    return 1
}

# ends each service: exit code 0 by SIGTERM
function stop_all() {
    local PID RC=0
    kill "${PIDS[@]}" 2> /dev/null
    for PID in "${PIDS[@]}"; do
        wait "$PID" || RC=1
    done
    PIDS=()
    return "$RC"
}

function start_all() {
    start ov_cc /etc/openvocs/ov_cc/config.json
    start ov_cc_vocs /etc/openvocs/config.yaml
    start ov_cc_ice_proxy /etc/openvocs/config.yaml
    start ov_cc_mixer /etc/openvocs/config.yaml
    start ov_cc_vad /etc/openvocs/config.yaml
    start ov_cc_merge /etc/openvocs/config.yaml
}

# login USER PASSWORD: at the vocs, by the websocket of the voice client. Exit code
# 0: logged in, 1: refused by the vocs, 2: no answer
function login() {
    python3 -B - "$1" "$2" "$NAME" << 'EOF_PY'
import sys
sys.path.insert(0, "scripts")
from smoke_test import Websocket
user, password, name = sys.argv[1:4]
try:
    ws = Websocket(443, name, "/api")
    ws.send({"event": "login", "uuid": "update-1", "client": "update-test",
             "parameter": {"user": user, "password": password}})
    answer = ws.receive()
    ws.close()
except Exception as error:
    print("login of %s: %s: %s" % (user, type(error).__name__, error))
    sys.exit(2)
if "error" in answer:
    print("login of %s: %r" % (user, answer["error"]))
    sys.exit(1)
sys.exit(0 if answer.get("response", {}).get("session") else 2)
EOF_PY
}

function login_refused() {
    login "$@" > "$WORK/login.txt"
    [ $? = 1 ] || { cat "$WORK/login.txt"; return 1; }
}

function configure() {
    /etc/openvocs/ov_config.sh "$NAME" > "$WORK/config.log" 2>&1 || {
        tail -n 20 "$WORK/config.log"
        return 1
    }
}

# where ov_cc has its DB: its configuration tells
function db_path() {
    python3 - << 'EOF_PY'
import json
print(json.load(open("/etc/openvocs/ov_cc/config.json"))["db"]["path"])
EOF_PY
}

# the libraries: no file, and no link which leads nowhere, is left of the version
# before, and they are named by the minor release (from 4.8 on)
function libraries_are_clean() {
    local FILE LEFT="" DIRECTORY MINOR
    MINOR="$(installed_version)"
    MINOR="${MINOR%%-*}"
    MINOR="${MINOR%.*}"
    DIRECTORY="$(dirname "$(find /usr/lib /usr/lib64 -name 'libov_base*.so' 2> /dev/null | head -n 1)")"
    for FILE in "$DIRECTORY"/libov_*; do
        if [ ! -e "$FILE" ]; then
            LEFT="$LEFT $FILE (leads nowhere)"
        elif [ "$type" = deb ]; then
            dpkg -S "$FILE" > /dev/null 2>&1 || LEFT="$LEFT $FILE"
        else
            rpm -qf "$FILE" > /dev/null 2>&1 || LEFT="$LEFT $FILE"
        fi
    done
    if [ "$MINOR" != 4.7 ] && [ ! -L "$(echo "$DIRECTORY"/libov_base*.so."$MINOR")" ]; then
        LEFT="$LEFT no libov_base.so.$MINOR"
    fi
    [ -z "$LEFT" ] || { echo "$LEFT"; return 1; }
}

# add_user USER: to the project of the example DB, with the password USER. While
# ov_cc does not run
function add_user() {
    local FILE HASH
    FILE="$(db_path)/auth/localhost/project@localhost/config.json"
    HASH="$(/usr/bin/ov_password "$1" 2> /dev/null | grep '^{' | tail -n 1)"
    python3 - "$FILE" "$1" "$HASH" << 'EOF_PY'
import json, sys
path, user, password = sys.argv[1:4]
db = json.load(open(path))
db["users"][user] = {"id": user, "password": json.loads(password)}
with open(path, "w") as f:      # (in place: its owner and mode stay)
    json.dump(db, f, indent=1)
EOF_PY
    DB_CHANGED=1
}

# the configuration: all but the script of the packages
function configuration() {
    find /etc/openvocs -type f ! -name ov_config.sh -print0 | sort -z |
        xargs -0 sha256sum
}

# each log store of ov_cc
function log_stores_read() {
    local DIRECTORY COUNT=0
    for DIRECTORY in /var/log/openvocs/messages/*/*/; do
        [ -d "$DIRECTORY" ] || continue
        /usr/bin/ov_cc_log -k /var/lib/openvocs/ov_cc/log.key "$DIRECTORY" \
            > "$WORK/log.txt" 2> "$WORK/log.err" || {
            tail -n 5 "$WORK/log.err"
            return 1
        }
        COUNT=$((COUNT + 1))
    done
    [ "$COUNT" -gt 0 ]
}

# works USERS...: the services installed, with the DB and the configuration there
function works() {

    local USER TEXT

    start_all
    check "the vocs is started" wait_for "vocs started, web server at" ov_cc_vocs
    # (told if they are other ones than those of its last run, which it keeps)
    if [ "$DB_CHANGED" = 1 ]; then
        check "the vocs has the users, roles and loops of the control" \
            wait_for "users, roles and loops of the control in use" ov_cc_vocs
        DB_CHANGED=0
    fi
    for TEXT in "ov_cc_ice_proxy:ICE proxy started for the manager" \
        "ov_cc_mixer:mixer started for the manager" \
        "ov_cc_vad:VAD started for the manager" \
        "ov_cc_merge:merges started for the manager"; do
        check "${TEXT%%:*} has its configuration" \
            wait_for "${TEXT#*:}" "${TEXT%%:*}"
    done
    for USER in "$@"; do
        check "$USER logs in" login "$USER" "$USER"
    done
    check "a wrong password is refused" login_refused "$1" "not the password"
    check "each service ends with exit code 0" stop_all
    check "ov_cc_log reads the log stores" log_stores_read
}

# The directories with a file "format" (ov_disk_format.h): the DB and the state of
# ov_cc, the DB of ov_cc_vocs. Without one it is the first format. Versions before
# 4.8.0 write none, and ignore it
FORMAT_DIRECTORIES=(/var/lib/openvocs/ov_cc/db /var/lib/openvocs/ov_cc
    /var/lib/openvocs/ov_cc_vocs)

function formats_are() {
    local DIRECTORY RC=0
    for DIRECTORY in "${FORMAT_DIRECTORIES[@]}"; do
        python3 - "$DIRECTORY/format" "$1" << 'EOF_PY' || RC=1
import json, sys
try:
    found = json.load(open(sys.argv[1]))["format"]
except Exception as error:
    sys.exit("%s: %s" % (sys.argv[1], error))
if found != int(sys.argv[2]):
    sys.exit("%s: format %r" % (sys.argv[1], found))
EOF_PY
    done
    return "$RC"
}

# ov_cc writes one with its first save, which there is none of here: it gets the one
# ov_cc_vocs wrote, so the versions before and the new ones find it everywhere
function formats_everywhere() {
    local DIRECTORY FORMAT=/var/lib/openvocs/ov_cc_vocs/format
    for DIRECTORY in "${FORMAT_DIRECTORIES[@]}"; do
        [ -e "$DIRECTORY/format" ] ||
            cp -a "$FORMAT" "$DIRECTORY/format" || return 1
    done
    formats_are 1
}

function hashes() {
    find "$1" -type f -exec sha256sum {} + | sort
}

# refuses COMMAND DIRECTORY CONTENT: the service does not work with this file
# "format" in the directory, and changes nothing there. ov_cc ends, ov_cc_vocs reads
# its DB once it has its configuration of ov_cc
function refuses() {
    local FILE="$2/format" BEFORE AFTER RC=0
    cp -a "$FILE" "$WORK/format"
    printf '%s\n' "$3" > "$FILE"
    BEFORE="$(hashes "$2")"
    if [ "$1" = ov_cc ]; then
        timeout -k 5 60 "${AS_SERVICE[@]}" /usr/bin/ov_cc \
            -c /etc/openvocs/ov_cc/config.json > "$WORK/$1.log" 2>&1 || RC=$?
        # (124, 137: it went on until timeout ended it)
        case "$RC" in 0 | 124 | 137) RC=1 ;; *) RC=0 ;; esac
        grep -q "Nothing is read or changed there" "$WORK/$1.log" || RC=1
    else
        start ov_cc /etc/openvocs/ov_cc/config.json
        start "$1" /etc/openvocs/config.yaml
        wait_for "Nothing is read or changed there" "$1" || RC=1
        sleep 2
        ! grep -q "vocs started, web server at" "$WORK/$1.log" || RC=1
        # (its exit code is no matter here: it may have ended)
        stop_all || true
    fi
    AFTER="$(hashes "$2")"
    cp -a "$WORK/format" "$FILE"
    [ "$RC" = 0 ] || tail -n 5 "$WORK/$1.log"
    [ "$RC" = 0 ] && [ "$BEFORE" = "$AFTER" ]
}

function later_formats_are_refused() {
    local LATER='{"format":999,"minor":0,"written_by":"99.0.0"}'
    local STATE=/var/lib/openvocs
    check "ov_cc refuses a DB of a later format" \
        refuses ov_cc "$STATE/ov_cc/db" "$LATER"
    check "ov_cc refuses a damaged file format" \
        refuses ov_cc "$STATE/ov_cc/db" '{"form'
    check "ov_cc refuses a state of a later format" \
        refuses ov_cc "$STATE/ov_cc" "$LATER"
    check "ov_cc_vocs refuses a DB of a later format" \
        refuses ov_cc_vocs "$STATE/ov_cc_vocs" "$LATER"
}

# as in docs/Installation.md, section 11
function back_up() {
    local DIRECTORY DIRECTORIES=()
    for DIRECTORY in etc/openvocs var/lib/openvocs var/lib/openvocs-config \
        var/log/openvocs; do
        [ ! -e "/$DIRECTORY" ] || DIRECTORIES+=("$DIRECTORY")
    done
    (umask 077 && tar --acls --xattrs --numeric-owner -C / -czf "$1" \
        "${DIRECTORIES[@]}")
}

function restore() {
    rm -rf /etc/openvocs /var/lib/openvocs /var/lib/openvocs-config \
        /var/log/openvocs
    tar --acls --xattrs --numeric-owner -C / -xpzf "$1"
}

#-------------------------------------------------------------------------------

grep -q " $NAME\$" /etc/hosts || echo "127.0.0.1 $NAME" >> /etc/hosts
[ "$type" != deb ] || apt-get update -qq

for VERSION in "${VERSIONS[@]}"; do

    STEP="$VERSION"
    SECONDS=0
    TREE="$(scripts/ci_former_release.sh "$VERSION" packages | tail -n 1)"
    if ! compgen -G "$TREE/packages/openvocs*.$type" > /dev/null; then
        echo "[UPDATE ] $VERSION: FAILED: no packages of it"
        failed=1
        continue
    fi
    echo "[UPDATE ] $VERSION: its packages are there after $SECONDS s"

    remove_all
    check "installed" install_from "$TREE/packages"
    FORMER="$(installed_version)"
    check "configured" configure
    # what an operator changes
    sed -i 's/"days"[ ]*:[ ]*[0-9]*/"days" : 77/' /etc/openvocs/ov_cc/config.json
    add_user "former"
    works former

    STEP="$VERSION -> new"
    BEFORE="$(configuration)"
    check "a backup is made" back_up "$WORK/backup.tar.gz"
    check "updated" install_from "$NEW"
    check "it is another version" [ "$FORMER" != "$(installed_version)" ]
    check "all packages are of one version" one_version
    check "nothing is left of the other libraries" libraries_are_clean
    check "the configuration is as it was" \
        [ "$BEFORE" = "$(configuration)" ]
    works former
    add_user "later"
    works former later
    if [ "$FORMATS" = 1 ]; then
        check "the files format are there" formats_everywhere
        later_formats_are_refused
    fi

    STEP="new -> $VERSION"
    check "gone back" install_from "$TREE/packages"
    check "it is the former version" [ "$FORMER" = "$(installed_version)" ]
    check "all packages are of one version" one_version
    check "nothing is left of the other libraries" libraries_are_clean
    check "the configuration is as it was" \
        [ "$BEFORE" = "$(configuration)" ]
    works former later

    # (without the backup: with what both versions wrote)
    STEP="new -> $VERSION -> new"
    check "updated" install_from "$NEW"
    works former later
    [ "$FORMATS" = 0 ] || check "the files format are kept" formats_are 1
    check "gone back once more" install_from "$TREE/packages"

    STEP="new -> $VERSION, backup"
    check "restored" restore "$WORK/backup.tar.gz"
    check "the configuration is as it was" \
        [ "$BEFORE" = "$(configuration)" ]
    works former
    # (added after the backup)
    add_user "later"

    # (the backup has no files format: the first one)
    STEP="$VERSION -> new again"
    check "updated" install_from "$NEW"
    works former later

    remove_all
done

rm -rf -- "${WORK:?}"

if [ "$failed" != 0 ]; then
    echo "[UPDATE ] FAILED"
    exit 1
fi
echo "[UPDATE ] passed: ${VERSIONS[*]}"
