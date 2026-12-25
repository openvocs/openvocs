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
#       ------------------------------------------------------------------------
#
#       Runs ov_config.sh of the package installed as an operator does: the
#       first time, again, after changes, after an update, with errors. Starts
#       ov_cc and ov_cc_vocs with what it created.
#
#       For a container, which is thrown away: it changes /etc/openvocs,
#       /var/lib/openvocs and /etc/hosts. Run by scripts/ci_package.sh.
#
#       ------------------------------------------------------------------------

set -eu

if [ "${CI:-}" != "true" ]; then
    echo "$0 changes the configuration of the system: only with CI=true"
    exit 1
fi

SCRIPTS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd /etc/openvocs

LOG="$(mktemp)"
NAME=voice.test
# the DB of ov_cc, not within its configuration (up to 4.5.7 ov_cc/auth)
DB=/var/lib/openvocs/ov_cc/db
failed=0

function check() {

    local WHAT="$1"
    shift

    if "$@"; then
        echo "[CI     ] ov_config: ok: $WHAT"
    else
        echo "[CI     ] ov_config: FAILED: $WHAT"
        failed=1
    fi
}

# run OK|FAILS ARGUMENTS...
function run() {

    local EXPECTED="$1"
    shift
    local RESULT=OK

    ./ov_config.sh "$@" > "$LOG" 2>&1 || RESULT=FAILS

    if [ "$RESULT" != "$EXPECTED" ]; then
        echo "[CI     ] ov_config: FAILED: $* should be $EXPECTED"
        cat "$LOG"
        failed=1
    fi
}

# all of it but the times
function state() {
    find /etc/openvocs /var/lib/openvocs -type f -print0 | sort -z |
        xargs -0 sha256sum
}

function unchanged() {
    [ "$1" = "$(state)" ]
}

# owner, group and mode of everything
function owners() {
    find /etc/openvocs /var/lib/openvocs /var/log/openvocs \
        -printf '%u:%g:%m %p\n' | sort
}

function contains() {
    grep -qF -- "$1" "$2"
}

function owner() {
    [ "$(stat -c '%U:%a' "$1")" = "$2" ]
}

# Nothing secret is readable by others. Within the configuration the group
# openvocs reads them (the keys and passwords of the services are root:openvocs
# 0640, see protect_config), no other group but root, and no group writes; the
# DB of ov_cc is of openvocs only.
function no_access() {
    [ -z "$(find /etc/openvocs -type f \( -name '*.key' -o -name 'password*' \
        -o -path '*/auth/*.json' \) \( -perm /027 -o \
        \( -perm /040 ! -group openvocs ! -group root \) \) -print)" ] &&
        [ -z "$(find "$DB" -type f \( -name '*.key' -o -name 'password*' \
            -o -path '*/auth/*.json' \) -perm /077 -print)" ]
}

function not_contains() {
    ! contains "$@"
}

function not() {
    ! "$@"
}

# --- the packages created the default one, ov_config_service.sh

SERVICES="cc vocs ice_proxy mixer vad merge interconnect"

check "packages: ov_cc" test -s ov_cc/config.json
check "packages: the services" test -s config.yaml
check "packages: ov_cc_vocs" test -s ov_cc_vocs/domains/domain.json
check "packages: what ov_cc assigns" test -s /var/lib/openvocs/ov_cc/config_store.json
check "packages: the password of admin" not_contains "4Ky/Oh0Z9OSrG1vx4gZ4LVAFqhBmHoIb0h8vsxi" \
    "$DB"/auth/localhost/config.json
check "packages: configuration" owner ov_cc/config.json root:640
check "packages: the DB of ov_cc" \
    owner "$DB"/auth/localhost/config.json openvocs:600
check "packages: the password of admin is in a file" \
    owner /var/lib/openvocs-config/admin_password root:600
check "packages: of root only" owner /var/lib/openvocs-config root:700
# hidden from ov_cc_vocs by its unit (InaccessiblePaths=- skips a missing one)
check "packages: the directory of the license" \
    owner /var/lib/openvocs/license openvocs:700
check "packages: the messages of ov_cc" owner /var/log/openvocs/messages openvocs:700

BEFORE="$(state)"
BEFORE_OWNERS="$(owners)"
for S in $SERVICES daemon; do
    /usr/lib/openvocs/ov_config_service.sh "$S" > "$LOG" 2>&1
done
check "packages: an existing configuration stays" unchanged "$BEFORE"
check "packages: and its owners" [ "$BEFORE_OWNERS" = "$(owners)" ]

# what is created belongs to root, the services read it; what was there of
# root as well (the configuration is root's, see protect_config)
chown root:root ov_cc_vocs/domains
rm ov_cc_vocs/domains/domain.json
/usr/lib/openvocs/ov_config_service.sh vocs > "$LOG" 2>&1
check "packages: a new file is of the services" \
    owner ov_cc_vocs/domains/domain.json root:640
check "packages: what was there is root's" \
    owner ov_cc_vocs/domains root:750
chown root:openvocs ov_cc_vocs/domains

# 4.5.7: the configuration was of openvocs. An update makes it root's on each
# host (here one of services only), though nothing is missing.
BEFORE="$(state)"
chown -R -h openvocs:openvocs services
chmod g+w services/password
/usr/lib/openvocs/ov_config_service.sh mixer > "$LOG" 2>&1
check "packages: 4.5.7: the configuration is made root's" \
    owner services/password root:640
check "packages: 4.5.7: its directories as well" owner services root:750
check "packages: 4.5.7: nothing else changes" unchanged "$BEFORE"
check "packages: 4.5.7: it tells so" contains "made root's" "$LOG"

# OV_CONFIG_SKIP=1 creates nothing, daemon is the same as mixer
mv config.yaml config.yaml.kept
BEFORE="$(state)"
OV_CONFIG_SKIP=1 /usr/lib/openvocs/ov_config_service.sh daemon > "$LOG" 2>&1
check "packages: OV_CONFIG_SKIP=1 creates nothing" unchanged "$BEFORE"
/usr/lib/openvocs/ov_config_service.sh daemon > "$LOG" 2>&1
check "packages: daemon creates config.yaml" cmp -s config.yaml config.yaml.kept
check "packages: of the services" owner config.yaml root:640
mv config.yaml.kept config.yaml

# root runs no ov_config.sh which somebody else may have changed or replaced
mv config.yaml config.yaml.kept
for CHANGE in "chmod g+w" "chown openvocs" "link"; do
    if [ "$CHANGE" = "link" ]; then
        mv ov_config.sh /root/ov_config.sh.kept
        ln -s /root/ov_config.sh.kept ov_config.sh
    else
        $CHANGE ov_config.sh
    fi
    check "packages: ov_config.sh after $CHANGE is not run" contains "is not run" \
        <(/usr/lib/openvocs/ov_config_service.sh daemon 2>&1)
    check "packages: nothing created after $CHANGE" test ! -e config.yaml
    if [ "$CHANGE" = "link" ]; then
        rm ov_config.sh
        mv /root/ov_config.sh.kept ov_config.sh
    fi
    chown root:root ov_config.sh
    chmod 0755 ov_config.sh
done
/usr/lib/openvocs/ov_config_service.sh daemon > "$LOG" 2>&1
check "packages: the one of root is run" cmp -s config.yaml config.yaml.kept
mv config.yaml.kept config.yaml

# (root may not write to a file of openvocs in this directory, protected_regular)
sed -i '$a # mine' config.yaml
rm ov_cc_vocs/domains/domain.json
BEFORE="$(state)"
/usr/lib/openvocs/ov_config_service.sh vocs > "$LOG" 2>&1
check "packages: what is missing is created" test -s ov_cc_vocs/domains/domain.json
check "packages: what is there stays" contains "# mine" config.yaml
rm ov_cc_vocs/domains/domain.json
check "packages: nothing else changes" unchanged "$BEFORE"

mv /usr/bin/ov_password /usr/bin/ov_password.gone
rm -rf config.yaml services/password* "$DB"/auth/ov_*
check "packages: it does not fail" \
    bash -c '/usr/lib/openvocs/ov_config_service.sh mixer > /dev/null 2>&1'
check "packages: it tells so" contains "Create it by hand" \
    <(/usr/lib/openvocs/ov_config_service.sh mixer 2>&1)
mv /usr/bin/ov_password.gone /usr/bin/ov_password

# no configuration again, and no DB: ov_config.sh copies the example DB of the
# package
rm -rf /var/lib/openvocs-config /var/lib/openvocs/ov_cc \
    /var/lib/openvocs/ov_cc_vocs/* config.yaml services/* certificate/* \
    ov_cc/config.json ov_cc/domains/* ov_cc_vocs/domains/* "$DB"/auth

# --- no configuration yet

BEFORE="$(state)"
run OK --help
check "help changes nothing" unchanged "$BEFORE"
run FAILS
run FAILS -x
run FAILS "a/../b"
run FAILS "$NAME" asterisk.test
OV_KEY_TYPE=foo run FAILS "$NAME"
check "errors change nothing" unchanged "$BEFORE"

run OK "$NAME"
check "the example DB" cmp -s "$DB"/auth/localhost/project@localhost/config.json \
    /usr/share/openvocs/ov_cc/auth/localhost/project@localhost/config.json
check "of the services" owner "$DB"/auth/localhost/config.json openvocs:600
check "password of admin shown" contains "The user admin has a new password" "$LOG"
check "users of the services" contains '"vocs_users" : [ "ov_vocs" ]' ov_cc/config.json
check "admins of the control" contains '"admins" : [ "admin" ]' ov_cc/config.json
check "the vocs registers as vocs" contains '{ "user" : "ov_vocs", "type" : "vocs" }' ov_cc/config.json
check "login of the vocs" contains "/etc/openvocs/services/password_vocs" config.yaml
check "nothing secret is readable" no_access
# (the check itself: a key readable by others, or by another group, is found)
chmod o+r services/services.key
check "a key readable by others is found" not no_access
chmod o-r services/services.key && chgrp users services/services.key
check "a key of another group is found" not no_access
chgrp openvocs services/services.key
check "nothing secret is readable again" no_access
check "the script is the one of root" owner ov_config.sh root:755
check "the directory is the one of root" owner . root:755
check "configuration" owner ov_cc/config.json root:640
check "state" owner /var/lib/openvocs/ov_cc openvocs:700
check "the configuration is read only for the services" owner ov_cc root:750
check "their keys too" owner services/services.key root:640
check "not readable by others" owner certificate root:750

# --- the files of this script of 4.5.7, within /var/lib/openvocs

mv /var/lib/openvocs-config /var/lib/openvocs/ov_config
run OK "$NAME"
check "4.5.7: the files of the script are taken over" \
    test -s /var/lib/openvocs-config/parameters -a ! -e /var/lib/openvocs/ov_config
check "4.5.7: of root" owner /var/lib/openvocs-config root:700

# one which openvocs replaced is not
cp -a /var/lib/openvocs-config /root/initial.kept
mv /var/lib/openvocs-config /var/lib/openvocs/ov_config
chown -R openvocs:openvocs /var/lib/openvocs/ov_config
run OK "$NAME"
check "4.5.7: one of openvocs is not taken over" contains "is no directory of root" "$LOG"
rm -rf /var/lib/openvocs/ov_config /var/lib/openvocs-config
mv /root/initial.kept /var/lib/openvocs-config

# --- again

BEFORE="$(state)"
run OK "$NAME"
check "the same again changes nothing" unchanged "$BEFORE"
check "password of admin is kept" not_contains "has a new password" "$LOG"

# what ov_cc removed from its DB (it writes the whole of it anew)
mv "$DB"/auth/localhost /root/localhost.kept
run OK "$NAME"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "a domain removed from the DB is not created again" \
    test ! -e "$DB"/auth/localhost
mv /root/localhost.kept "$DB"/auth/localhost

sed -i 's/1445/9445/' ov_cc/config.json
BEFORE="$(state)"
run OK "$NAME"
check "changes are kept" unchanged "$BEFORE"

# --- a configuration of ov_cc of 4.6.3 or before, without control/admins:
# told, not changed

cp -p ov_cc/config.json /root/ov_cc_config.kept
sed -i '/"admins"/d' ov_cc/config.json
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "without admins: told" contains "has no control/admins" "$LOG"
check "without admins: not added" not_contains '"admins"' ov_cc/config.json
run OK "$NAME"
check "without admins: told by ov_config.sh too" \
    contains "has no control/admins" "$LOG"
check "without admins: kept" not_contains '"admins"' ov_cc/config.json
# an empty list is none, an "admins" of another section neither (parsed by
# python3 here; without it by what it looks like, which tells the empty list)
sed -i 's/"admins" : \[ "admin" \]/"admins" : [ ]/' ov_cc/config.json
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "empty admins: told" contains "has no control/admins" "$LOG"
run OK "$NAME"
check "empty admins: told by ov_config.sh too" \
    contains "has no control/admins" "$LOG"
if command -v python3 > /dev/null 2>&1; then
    cp -p /root/ov_cc_config.kept ov_cc/config.json
    sed -i -e 's/"admins" : \[ "admin" \]/"x" : [ ]/' \
        -e 's/^{/{ "elsewhere" : { "admins" : [ "admin" ] },/' ov_cc/config.json
    /usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
    check "admins of another section: told" contains "has no control/admins" "$LOG"
    mv /usr/bin/python3 /usr/bin/python3.gone
    sed -i 's/"elsewhere" : { "admins" : \[ "admin" \] }/"elsewhere" : { "admins" : [] }/' \
        ov_cc/config.json
    /usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
    check "empty admins without python3: told" \
        contains "has no control/admins" "$LOG"
    cp -p /root/ov_cc_config.kept ov_cc/config.json
    /usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
    check "with admins without python3: nothing told" \
        not_contains "has no control/admins" "$LOG"
    mv /usr/bin/python3.gone /usr/bin/python3
fi
cp -p /root/ov_cc_config.kept ov_cc/config.json && rm -f /root/ov_cc_config.kept
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "with admins: nothing told" not_contains "has no control/admins" "$LOG"
run OK "$NAME"
check "with admins: nothing told by ov_config.sh" \
    not_contains "has no control/admins" "$LOG"

# --- an update from a version which kept no parameters

rm -rf /var/lib/openvocs-config
run OK "$NAME"
check "changes are kept after an update" contains 9445 ov_cc/config.json
check "and it is told" contains "/etc/openvocs/ov_cc/config.json, new:" "$LOG"

# --- an update from 4.5.7, with the DB of ov_cc within its configuration: the
# package of ov_cc moves it (ov_cc is not running here)

mv "$DB"/auth ov_cc/auth
echo '{}' > ov_cc/state.json
# (4.5.7 gave all of /etc/openvocs to openvocs)
chown -R openvocs:openvocs ov_cc
sed -i "s#\"$DB\"#\"/etc/openvocs/ov_cc\"#" ov_cc/config.json
check "4.5.7: the former DB" contains '"/etc/openvocs/ov_cc"' ov_cc/config.json
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: the DB is moved" test -s "$DB"/auth/localhost/config.json
check "4.5.7: with its state" test -s "$DB"/state.json
check "4.5.7: nothing is left" test ! -e ov_cc/auth -a ! -e ov_cc/state.json
check "4.5.7: the configuration names it" contains "\"$DB\"" ov_cc/config.json
check "4.5.7: not the domains" contains '"/etc/openvocs/ov_cc/domains"' \
    ov_cc/config.json
check "4.5.7: of the services" owner "$DB"/auth/localhost/config.json openvocs:600
check "4.5.7: the configuration too" owner ov_cc/config.json root:640
check "4.5.7: it is told" contains "The DB of ov_cc was moved" "$LOG"
BEFORE="$(state)"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: once only" unchanged "$BEFORE"

# a link of openvocs within its directory leads the move nowhere else
mv "$DB"/auth ov_cc/auth
sed -i "s#\"$DB\"#\"/etc/openvocs/ov_cc\"#" ov_cc/config.json
chown -R openvocs:openvocs ov_cc
rm -rf "$DB" && mkdir -p /root/elsewhere.db && ln -s /root/elsewhere.db "$DB"
# entries of root within the directory of openvocs: changed by their path,
# which openvocs could replace by a link, so not at all while the DB is left
mkdir -m 0755 ov_cc/of_root.d && install -m 0644 /dev/null ov_cc/of_root.f
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: nothing moved through a link" test -z "$(ls -A /root/elsewhere.db)"
check "4.5.7: it is told" contains "is a link" "$LOG"
check "4.5.7: left, no directory is changed within" \
    owner ov_cc/of_root.d root:755
check "4.5.7: left, no file is changed within" owner ov_cc/of_root.f root:644
rm -rf ov_cc/of_root.d ov_cc/of_root.f
rm -f "$DB" && rm -rf /root/elsewhere.db
mkdir -m 0700 "$DB" && chown openvocs:openvocs "$DB"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: moved once the link is gone" test -s "$DB"/auth/localhost/config.json

# The packages of the other services may be configured before the one of ov_cc
# (dpkg and rpm choose the order): they leave its DB alone, ov_cc moves it.

function former_db() {
    mv "$DB"/auth ov_cc/auth
    echo '{"state" : "former"}' > ov_cc/state.json
    rm -f "$DB"/state.json
    sed -i "s#\"$DB\"#\"/etc/openvocs/ov_cc\"#" ov_cc/config.json
    chown -R openvocs:openvocs ov_cc
    chmod 0700 ov_cc
    FORMER_DB="$(hashes ov_cc)"
}

# of the DB at DIRECTORY, by its names within
function hashes() {
    (cd "$1" && find auth state.json -type f -print0 2> /dev/null |
        sort -z | xargs -0r sha256sum)
}

# what 4.6.9 made of it: root's, as the rest of the configuration
function made_roots() {
    chown -R root:openvocs ov_cc
    find ov_cc -type d -exec chmod 0750 {} +
    find ov_cc -type f -exec chmod 0640 {} +
}

function owners_ov_cc() {
    find ov_cc -printf '%u:%g:%m %p\n' | sort
}

# DB is all of the former one, and ov_cc is able to change it
function moved() {
    local WHAT="$1"
    check "$WHAT: moved, all of it" [ "$FORMER_DB" = "$(hashes "$DB")" ]
    check "$WHAT: nothing is left" test ! -e ov_cc/auth -a ! -e ov_cc/state.json
    check "$WHAT: the configuration names it" contains "\"$DB\"" ov_cc/config.json
    check "$WHAT: all of it is openvocs'" \
        [ -z "$(find "$DB" ! -user openvocs -print)" ]
    check "$WHAT: of nobody else" no_access
    check "$WHAT: ov_cc writes it" setpriv --reuid=openvocs --regid=openvocs \
        --clear-groups sh -c "cd / && mkdir '$DB/auth.new.t' &&
            mv '$DB/auth' '$DB/auth.old.t' && mv '$DB/auth.old.t' '$DB/auth' &&
            rmdir '$DB/auth.new.t' && : >> '$DB/state.json'"
    check "$WHAT: the configuration is root's" owner ov_cc/config.json root:640
    check "$WHAT: nothing half copied" test ! -e "$DB"/.ov_config.move
}

# nothing of the former one is changed, nor anything at the new place
function not_moved() {
    local WHAT="$1"
    check "$WHAT: all of the DB is left" [ "$FORMER_DB" = "$(hashes ov_cc)" ]
    check "$WHAT: the configuration names it still" \
        contains '"/etc/openvocs/ov_cc"' ov_cc/config.json
    check "$WHAT: nothing half copied" test ! -e "$DB"/.ov_config.move
}

for S in mixer vocs ice_proxy vad merge interconnect daemon; do
    former_db
    BEFORE_OWNERS="$(owners_ov_cc)"
    /usr/lib/openvocs/ov_config_service.sh "$S" > "$LOG" 2>&1
    not_moved "4.5.7: $S before cc"
    check "4.5.7: $S before cc: owners and modes stay" \
        [ "$BEFORE_OWNERS" = "$(owners_ov_cc)" ]
    check "4.5.7: $S before cc: the rest is root's" owner services root:750
    check "4.5.7: $S before cc: no other DB" test ! -e "$DB"/auth
    /usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
    moved "4.5.7: cc after $S"
done

# the login of the services is missing: not created in a DB nobody uses, which
# would stop the move; the package of ov_cc creates it
former_db
mv ov_cc/auth/ov_vocs /root/ov_vocs.kept
mv services/password_vocs /root/password_vocs.kept
/usr/lib/openvocs/ov_config_service.sh mixer > "$LOG" 2>&1
check "4.5.7: no user in another DB" test ! -e "$DB"/auth
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: the user is created with the move" \
    test -s "$DB"/auth/ov_vocs/config.json -a -s services/password_vocs
check "4.5.7: next to the others" test -s "$DB"/auth/localhost/config.json
rm -rf "$DB"/auth/ov_vocs services/password_vocs
mv /root/ov_vocs.kept "$DB"/auth/ov_vocs
mv /root/password_vocs.kept services/password_vocs

# 4.6.9: the DB is root's by the package of another service, not moved yet
former_db
made_roots
/usr/lib/openvocs/ov_config_service.sh mixer > "$LOG" 2>&1
not_moved "4.6.9: root's DB, mixer"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "4.6.9: root's DB"

# 4.6.9: and state.json moved, but not auth
former_db
made_roots
mv ov_cc/state.json "$DB"/state.json
chown openvocs:openvocs "$DB"/state.json
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "4.6.9: state.json without auth"

# The file "format" next to auth, and one nobody knows within it: moved with the
# DB. The one of the DB which is moved counts, it never stops the move
former_db
echo 2 > ov_cc/format
echo unknown > ov_cc/auth/localhost/unknown.txt
chown openvocs:openvocs ov_cc/format ov_cc/auth/localhost/unknown.txt
FORMER_DB="$(hashes ov_cc)"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "format"
check "format: moved as well" [ "$(cat "$DB"/format)" = 2 -a ! -e ov_cc/format ]
check "format: what nobody knows as well" test -s "$DB"/auth/localhost/unknown.txt
rm -f "$DB"/auth/localhost/unknown.txt

former_db
echo 1 > ov_cc/format
chown openvocs:openvocs ov_cc/format
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "format, another one is there"
check "format: the one of the DB which is moved" \
    [ "$(cat "$DB"/format)" = 1 -a ! -e ov_cc/format ]

# (a run which was interrupted before the configuration was changed, ov_cc has
# written its format there since)
former_db
echo 1 > ov_cc/format
cp -a ov_cc/auth ov_cc/state.json "$DB"/
echo 2 > "$DB"/format
chown openvocs:openvocs ov_cc/format "$DB"/format
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "format, the DB is there"
check "format: the one which is there stays" \
    [ "$(cat "$DB"/format)" = 2 -a ! -e ov_cc/format ]

# (one which was interrupted while the former one was removed)
cp -a "$DB"/auth ov_cc/auth
echo 1 > ov_cc/format
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "format: the rest of the former DB is removed" \
    test ! -e ov_cc/auth -a ! -e ov_cc/format
check "format: not told as another DB" not_contains "another DB" "$LOG"

echo 1 > ov_cc/format
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "format: alone it is no DB" not_contains "another DB" "$LOG"
rm -f ov_cc/format "$DB"/format

# (as the services write it: another version wrote it is no other DB)
former_db
echo '{"format":1,"minor":0,"written_by":"4.8.0"}' > ov_cc/format
cp -a ov_cc/auth ov_cc/state.json "$DB"/
echo '{"format":1,"minor":0,"written_by":"4.8.1"}' > "$DB"/format
echo '{"former"' > "$DB"/state.json.damaged-1797940000
chmod 0644 "$DB"/state.json.damaged-1797940000
chown openvocs:openvocs ov_cc/format "$DB"/format "$DB"/state.json.damaged-*
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "format, written by another version"
check "format, written by another version: stays" contains 4.8.1 "$DB"/format
check "format, written by another version: no two DBs" \
    not_contains "which differ" "$LOG"
check "a damaged file kept aside: stays, of openvocs only" \
    owner "$DB"/state.json.damaged-1797940000 openvocs:600
rm -f "$DB"/format "$DB"/state.json.damaged-*

# two which differ: neither is changed, it is told what to do, which works
former_db
made_roots
mkdir -p "$DB"/auth/localhost && echo '{"newer" : 1}' > "$DB"/auth/localhost/config.json
chown -R openvocs:openvocs "$DB"
echo '{"format":1,"minor":0,"written_by":"4.8.1"}' > ov_cc/format
chown openvocs:openvocs ov_cc/format
FORMER_DB="$(hashes ov_cc)"
OTHER="$(hashes "$DB")"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
not_moved "two DBs"
check "two DBs: what is missing is told, with its format" \
    contains "cp -a /root/ov_cc.other/format $DB/" "$LOG"
check "two DBs: the other one stays" [ "$OTHER" = "$(hashes "$DB")" ]
check "two DBs: told" contains "there are two which differ" "$LOG"
check "two DBs: and what to do" \
    contains "mv -T $DB /var/lib/openvocs/ov_cc/db.other" "$LOG"
run OK "$NAME"
not_moved "two DBs, the full run"
check "two DBs, the full run: the other one stays" [ "$OTHER" = "$(hashes "$DB")" ]
# another name: the configuration is created again, and names the DB in use
mkdir -m 0700 /root/kept
cp -a /etc/openvocs /root/kept/etc
cp -a /var/lib/openvocs /root/kept/state
cp -a /var/lib/openvocs-config /root/kept/initial
run OK other.test
not_moved "two DBs, another name"
check "two DBs, another name: created again" contains other.test ov_cc/config.json
check "two DBs, another name: the other one stays" [ "$OTHER" = "$(hashes "$DB")" ]
rm -rf ./* /var/lib/openvocs/* /var/lib/openvocs-config
cp -a /root/kept/initial /var/lib/openvocs-config
cp -a /root/kept/state/. /var/lib/openvocs/
cp -a /root/kept/etc/. .
rm -rf /root/kept
mv -T "$DB" /var/lib/openvocs/ov_cc/db.other
run OK --service cc
moved "two DBs, one put aside"
rm -rf /var/lib/openvocs/ov_cc/db.other "$DB"/format

# interrupted before the configuration was changed: the copy is the same
former_db
cp -a ov_cc/auth "$DB"/auth
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "interrupted"

# one file cannot be copied: nothing is moved, not state.json alone
former_db
install -m 0600 /dev/null ov_cc/auth/of_root
FORMER_DB="$(hashes ov_cc)"
BEFORE_OWNERS="$(owners_ov_cc)"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
not_moved "not all of it readable"
check "not all of it readable: owners and modes stay" \
    [ "$BEFORE_OWNERS" = "$(owners_ov_cc)" ]
check "not all of it readable: nothing at the new place" \
    test ! -e "$DB"/auth -a ! -e "$DB"/state.json
check "not all of it readable: told" contains "NOT saved" "$LOG"
rm ov_cc/auth/of_root
FORMER_DB="$(hashes ov_cc)"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "readable again"

# a DB which is left (a link at its new place): the package of another service
# does not change it
former_db
rm -rf "$DB" && mkdir -m 0700 /root/elsewhere.db && ln -s /root/elsewhere.db "$DB"
mkdir -m 0755 ov_cc/of_root.d && install -m 0644 /dev/null ov_cc/of_root.f
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
BEFORE_OWNERS="$(owners_ov_cc)"
/usr/lib/openvocs/ov_config_service.sh mixer > "$LOG" 2>&1
check "left DB: mixer changes neither owners nor modes" \
    [ "$BEFORE_OWNERS" = "$(owners_ov_cc)" ]
not_moved "left DB, mixer"
check "left DB: nothing written through the link" \
    test -z "$(ls -A /root/elsewhere.db)"
rm -rf ov_cc/of_root.d ov_cc/of_root.f
rm -f "$DB" && rm -rf /root/elsewhere.db
mkdir -m 0700 "$DB" && chown openvocs:openvocs "$DB"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "left DB, the link is gone"

# no configuration of ov_cc, but a DB of 4.5.7: not replaced by the example
former_db
cp -p ov_cc/config.json /root/ov_cc_config.kept
rm ov_cc/config.json
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
moved "4.5.7 without a configuration"
sed "s#\"/etc/openvocs/ov_cc\"#\"$DB\"#" /root/ov_cc_config.kept > ov_cc/config.json
rm /root/ov_cc_config.kept

# rpm sets the directory of ov_cc to root:openvocs 0750 before %post (spec)
mv "$DB"/auth ov_cc/auth
sed -i "s#\"$DB\"#\"/etc/openvocs/ov_cc\"#" ov_cc/config.json
chown -R openvocs:openvocs ov_cc/auth
chown root:openvocs ov_cc && chmod 0750 ov_cc
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7 rpm: the DB is moved" test -s "$DB"/auth/localhost/config.json
check "4.5.7 rpm: nothing is left" test ! -e ov_cc/auth
check "4.5.7 rpm: closed again" owner ov_cc root:750
rm -f "$DB"/state.json

# --- commands which tell what they are asked, or fail: before the ones of the
# system in PATH

STUB=/root/stub
mkdir -p "$STUB" && chmod 0755 /root "$STUB"

# stub NAME: a command with the script of stdin (REAL: the one of the system)
function stub() {
    local REAL
    REAL="$(command -v "$1" || true)"
    { echo '#!/bin/bash'; echo "REAL='$REAL'"; cat; } > "$STUB/$1.new"
    chmod 0755 "$STUB/$1.new"
    mv "$STUB/$1.new" "$STUB/$1"
}

# no_stubs: only those of the system again
function no_stubs() {
    rm -f "${STUB:?}"/*
    hash -r
}

# cc: the package of ov_cc with the stubs. Fails if it does not end within some
# minutes (one which waits for a FIFO does not)
function cc() {
    local RC=0
    PATH="$STUB:$PATH" timeout -k 5 300 \
        /usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1 || RC=$?
    [ "$RC" -lt 124 ]
}

# systemd with ov_cc in the state $1, which a stop and a start change
function systemd_with() {
    echo "$1" > "$STUB/state"
    : > "$STUB/calls"
    stub systemctl << 'EOF_STUB'
D="$(dirname "$0")"
case "$1 $2 $3" in
    "is-active --quiet ov_cc.service") grep -qx active "$D/state" ;;
    "is-active ov_cc.service "*)
        STATE="$(cat "$D/state")"
        echo "$STATE"
        # (it ends meanwhile)
        [ "$STATE" != deactivating ] || cp "$D/next" "$D/state"
        ;;
    "is-active "*) echo inactive; exit 3 ;;
    "stop ov_cc.service "*) echo stop >> "$D/calls"; echo inactive > "$D/state" ;;
    "start ov_cc.service "*) echo start >> "$D/calls"; echo active > "$D/state" ;;
esac
EOF_STUB
}

function calls() {
    [ "$(tr '\n' ' ' < "$STUB/calls")" = "$1" ]
}

# The commands ov_config.sh told (LOG) from the line with $1 up to the one
# with $2, run as they are
function follow() {
    sed -n "/$1/,/$2/s/^    sudo //p" "$LOG" > "$STUB/told"
    test -s "$STUB/told" && PATH="$STUB:$PATH" bash -e "$STUB/told" > "$LOG" 2>&1
}

function line_of() {
    grep -nE -m1 -- "$1" "$STUB/log" | cut -d: -f1
}

# --- a power loss while the DB is moved: the copy and the configuration are
# written to the disk before the former DB is removed

former_db
: > "$STUB/log" && chmod 0666 "$STUB/log"
for C in sync rm; do
    stub "$C" << 'EOF_STUB'
echo "$(basename "$0") $PWD: $*" >> "$(dirname "$0")/log"
exec "$REAL" "$@"
EOF_STUB
done
cc
moved "power loss"
REMOVED="$(line_of '^rm /etc/openvocs/ov_cc: .*\./auth$')"
CONFIG_FILE="$(line_of '^sync /etc/openvocs/ov_cc: .*\.ov_config\.')"
CONFIG_NAME="$(line_of '^sync /etc/openvocs/ov_cc: (-- )?\.$')"
check "power loss: the former DB is removed" test -n "$REMOVED"
check "power loss: the configuration is synced before" \
    test "${CONFIG_FILE:-999999}" -lt "${REMOVED:-0}"
check "power loss: and its directory, after the file" test \
    "${CONFIG_NAME:-999999}" -lt "${REMOVED:-0}" -a \
    "${CONFIG_FILE:-999999}" -lt "${CONFIG_NAME:-0}"
SYNCED=yes
while IFS= read -r F; do
    L="$(line_of "^sync .* $F( |\$)")"
    if [ "${L:-999999}" -ge "${CONFIG_FILE:-0}" ]; then
        echo "not synced before the configuration names it: $F"
        SYNCED=no
    fi
done < <(find "$DB"/auth "$DB"/state.json)
for F in "$DB" /var/lib/openvocs/ov_cc; do
    L="$(line_of "^sync $F: (-- )?\\.\$")"
    [ "${L:-999999}" -lt "${CONFIG_FILE:-0}" ] || SYNCED=no
done
check "power loss: each file and directory of the DB before that" \
    [ "$SYNCED" = yes ]
[ "$SYNCED" = yes ] || cat "$STUB/log"
no_stubs

# --- the password of the example for admin: up to 4.6.10 an installation within
# a chroot left it, as systemctl is-active --quiet ends with 0 there

ADMIN_FILE=/var/lib/openvocs-config/admin_password
CONFIG_DB="$DB/auth/localhost/config.json"
USERS="$DB/auth/localhost/project@localhost/config.json"
EXAMPLE=/usr/share/openvocs/ov_cc/auth/localhost
cp -a "$CONFIG_DB" /root/admin.kept
cp -a "$USERS" /root/users.kept

function example_admin() {
    rm -f "${ADMIN_FILE:?}"*
    cp "$EXAMPLE/config.json" "$CONFIG_DB"
    cp "$EXAMPLE/project@localhost/config.json" "$USERS"
    chown -R openvocs:openvocs "$DB"/auth/localhost
    chmod 0600 "$CONFIG_DB" "$USERS"
}

# password_is USER PASSWORD FILE: checked as ov_cc does (0: it is)
function password_is() {
    python3 -I - "$@" << 'EOF_PY'
import base64, hashlib, json, sys
p = json.load(open(sys.argv[3]))["users"][sys.argv[1]]["password"]
h = base64.b64decode(p["hash"])
sys.exit(h != hashlib.pbkdf2_hmac("sha3_512", sys.argv[2].encode(),
    base64.b64decode(p["salt"]), int(p.get("workfactor", 1024)), len(h)))
EOF_PY
}

# admin_changed WHAT: a random password, which is in the file of root
function admin_changed() {
    check "$1: admin has no longer the one of the example" \
        not password_is admin admin "$CONFIG_DB"
    check "$1: the new one is in the file" owner "$ADMIN_FILE" root:600
    check "$1: and works" password_is admin "$(cat "$ADMIN_FILE" 2> /dev/null)" \
        "$CONFIG_DB"
    check "$1: it is told" contains "The user admin has a new password" "$LOG"
    check "$1: but not shown" not_contains \
        "$(cat "$ADMIN_FILE" 2> /dev/null || echo openvocs)" "$LOG"
    check "$1: the DB is of ov_cc" owner "$CONFIG_DB" openvocs:600
    check "$1: the example users keep theirs" cmp -s \
        "$EXAMPLE/project@localhost/config.json" "$USERS"
    BEFORE="$(state)"
    cc
    check "$1: once only" unchanged "$BEFORE"
}

stub systemctl << 'EOF_STUB'
echo "Running in chroot, ignoring command '$1'" >&2
exit 0
EOF_STUB
example_admin
cc
admin_changed "chroot"
example_admin
PATH="$STUB:$PATH" run OK "$NAME"
check "chroot, the full run: admin has a new password" \
    not password_is admin admin "$CONFIG_DB"
check "chroot, the full run: it is shown" \
    contains "The user admin has a new password" "$LOG"
former_db
cc
moved "chroot"

# ov_cc runs: it has the DB in memory
for S in active activating reloading; do
    systemd_with "$S"
    example_admin
    cc
    check "admin, ov_cc is $S: stopped and started" calls "stop start "
    admin_changed "ov_cc is $S"
done
echo inactive > "$STUB/next"
systemd_with deactivating
example_admin
cc
check "admin, stopped by somebody: it stays so" calls ""
admin_changed "ov_cc is deactivating"

# after a login ov_cc replaces the record by one of today's parameters, and it
# writes its JSON without spaces
example_admin
JSON="$(ov_password <<< admin | tail -n 1)"
python3 -I - "$CONFIG_DB" "$JSON" << 'EOF_PY'
import json, sys
d = json.load(open(sys.argv[1]))
d["users"]["admin"]["password"] = json.loads(sys.argv[2])
d["users"]["admin"]["name"] = 'a "quoted\\" } name\\'
s = json.dumps(d, separators=(",", ":")).replace("/", "\\/")
open(sys.argv[1], "w").write(s)
EOF_PY
cp "$CONFIG_DB" /root/rehashed
cc
admin_changed "another record of the same password"
check "another record: nothing else changes" python3 -I -c '
import json, sys
a, b = (json.load(open(f)) for f in sys.argv[1:])
a["users"]["admin"].pop("password"); b["users"]["admin"].pop("password")
sys.exit(a != b)' "$CONFIG_DB" /root/rehashed
rm -f /root/rehashed

# an example user is meant to have its name as password, but not as admin of
# the control
cp -a ov_cc/config.json /root/ov_cc_config.kept
sed -i 's/"admins" : \[ "admin" \]/"admins" : [ "admin", "user2" ]/' ov_cc/config.json
example_admin
cc
check "an example user as admin of the control: a new password" \
    password_is user2 "$(cat "$ADMIN_FILE.user2" 2> /dev/null)" "$USERS"
check "and the other ones keep theirs" password_is user1 user1 "$USERS"
check "and admin has one" password_is admin "$(cat "$ADMIN_FILE" 2> /dev/null)" \
    "$CONFIG_DB"
cp -a /root/ov_cc_config.kept ov_cc/config.json
rm -f /root/ov_cc_config.kept "${ADMIN_FILE:?}"*

# a password which is not the one of the example stays
cp -a /root/admin.kept "$CONFIG_DB"
cp -a /root/users.kept "$USERS"
systemd_with active
BEFORE="$(state)"
cc
check "admin with another password: nothing changes" unchanged "$BEFORE"
check "admin with another password: ov_cc is not stopped" calls ""

# --- the move is aborted: ov_cc, which was stopped for it, runs again

function aborted() {
    check "$1: ov_cc is started again" calls "stop start "
    not_moved "$1"
    check "$1: owners and modes stay" [ "$BEFORE_OWNERS" = "$(owners_ov_cc)" ]
}

for WHAT in "sed fails" "a signal"; do
    former_db
    BEFORE_OWNERS="$(owners_ov_cc)"
    systemd_with active
    echo "$WHAT" > "$STUB/what"
    stub sed << 'EOF_STUB'
if [[ "$*" == *'"/var/lib/openvocs/ov_cc/db"'* ]]; then
    [ "$(cat "$(dirname "$0")/what")" != "a signal" ] || kill -TERM "$PPID"
    exit 1
fi
exec "$REAL" "$@"
EOF_STUB
    cc
    aborted "aborted, $WHAT"
    [ "$WHAT" = "a signal" ] ||
        check "aborted, $WHAT: nothing at the new place" test ! -e "$DB"/auth
    no_stubs
    rm -rf "${DB:?}"/auth "${DB:?}"/state.json
    cc
    moved "after: aborted, $WHAT"
done

former_db
BEFORE_OWNERS="$(owners_ov_cc)"
systemd_with active
mv /var/lib/openvocs-config/backup /root/backup.kept
: > /var/lib/openvocs-config/backup
cc
aborted "no directory for the backup"
rm -f /var/lib/openvocs-config/backup
mv /root/backup.kept /var/lib/openvocs-config/backup
systemd_with active
cc
check "aborted before: stopped and started" calls "stop start "
moved "aborted before"

former_db
systemd_with deactivating
echo active > "$STUB/next"
cc
check "restarted by somebody: stopped once it is up" calls "stop start "
moved "restarted by somebody"
no_stubs

# --- no file can be written (a full disk): nothing is left of it

stub dd << 'EOF_STUB'
if [[ "$*" == *"of=.ov_config."* ]]; then
    "$REAL" "$@" count=1 bs=10
    echo "dd: No space left on device" >&2
    exit 1
fi
exec "$REAL" "$@"
EOF_STUB
mv config.yaml /root/config.yaml.kept
PATH="$STUB:$PATH" run FAILS "$NAME"
check "full disk: told" contains "No space left" "$LOG"
check "full disk: nothing is left" [ -z "$(find /etc/openvocs /var/lib/openvocs \
    /var/lib/openvocs-config -name '.ov_config*' -print)" ]
rm -f config.yaml
mv /root/config.yaml.kept config.yaml
no_stubs

# --- a FIFO of openvocs: root does not wait for its writer

function fifo_of_openvocs() {
    setpriv --reuid=openvocs --regid=openvocs --clear-groups mkfifo "$1"
}

for F in state.json auth/localhost/fifo.json; do
    former_db
    [ "$F" != state.json ] || rm ov_cc/state.json
    fifo_of_openvocs "ov_cc/$F"
    FORMER_DB="$(hashes ov_cc)"
    check "a FIFO as $F: it ends" cc
    not_moved "a FIFO as $F"
    check "a FIFO as $F: told" contains "a FIFO" "$LOG"
    rm "ov_cc/$F"
    cc
    moved "without the FIFO $F"
done
former_db
fifo_of_openvocs "$DB"/state.json
check "a FIFO at the new place: it ends" cc
not_moved "a FIFO at the new place"
rm "$DB"/state.json
cc
moved "without the FIFO at the new place"
mv ov_cc/config.json /root/ov_cc_config.kept
mkfifo ov_cc/config.json
check "a FIFO as config.json: it ends" cc
rm ov_cc/config.json
mv /root/ov_cc_config.kept ov_cc/config.json

# --- directories replaced by links: nothing is created where they lead

mkdir -m 0755 /root/elsewhere
mv ov_cc /root/ov_cc.kept
ln -s /root/elsewhere ov_cc
run FAILS "$NAME"
check "ov_cc is a link: nothing is created there" test -z "$(ls -A /root/elsewhere)"
rm ov_cc && mv /root/ov_cc.kept ov_cc
mv "$DB"/auth /root/auth.kept
ln -s /root/elsewhere "$DB"/auth
mv services/password /root/password.kept
run FAILS "$NAME"
check "auth is a link: nothing is created there" test -z "$(ls -A /root/elsewhere)"
rm "$DB"/auth && mv /root/auth.kept "$DB"/auth
rm -f services/password && mv /root/password.kept services/password
rm -rf /root/elsewhere

# --- two DBs: what is told is run as it is

function forget_db() {
    rm -rf ov_cc/auth ov_cc/state.json /var/lib/openvocs/ov_cc/db.other \
        /root/ov_cc.other
}

# the DB as it was before these
function restore_db() {
    forget_db
    rm -rf "${DB:?}"
    cp -a /root/db.kept "$DB"
    cp -a /root/password.kept services/password
}

cp -a "$DB" /root/db.kept
cp -a services/password /root/password.kept
STATE='{"authenticators" : {"alice" : ["KEY-OF-ALICE"]}}'

function localhost_of() {
    (cd "$1/auth/localhost" && find . -type f -print0 | sort -z |
        xargs -0 sha256sum)
}

# split_db: 4.6.9 moved state.json only, and created logins at the new place
function split_db() {
    former_db
    made_roots
    echo "$STATE" > "$DB"/state.json
    rm ov_cc/state.json
    mkdir -p "$DB"/auth
    cp -a ov_cc/auth/ov_vocs "$DB"/auth/ov_vocs
    echo >> "$DB"/auth/ov_vocs/config.json
    chown -R openvocs:openvocs "$DB"
    LOGIN="$(sha256sum < "$DB"/auth/ov_vocs/config.json)"
    LOCALHOST="$(localhost_of ov_cc)"
}

# used_db WHAT: all of localhost, the authenticators, the logins of the services
function used_db() {
    check "$1: the users and loops" [ "$LOCALHOST" = "$(localhost_of "$DB")" ]
    check "$1: the authenticators" [ "$STATE" = "$(cat "$DB"/state.json)" ]
    check "$1: the login of the vocs" \
        [ "$LOGIN" = "$(sha256sum < "$DB"/auth/ov_vocs/config.json)" ]
    check "$1: the login of the services" test -s "$DB"/auth/ov_services/config.json
    check "$1: configured" contains "\"$DB\"" ov_cc/config.json
    check "$1: of ov_cc" [ -z "$(find "$DB" ! -user openvocs -print)" ]
    check "$1: of nobody else" no_access
    check "$1: nothing is left" test ! -e ov_cc/auth -a ! -e ov_cc/state.json
    check "$1: ov_cc runs" [ "$(cat "$STUB/state")" = active ]
}

systemd_with active
split_db
cc
check "split DB: told" contains "there are two which differ" "$LOG"
check "split DB: what is told works" follow "To use that one" "To use the one at"
used_db "split DB"
restore_db

# the other one: that DB has no localhost, but the state
split_db
cc
check "split DB, the new one: what is told works" \
    follow "To use the one at" "nothing else"
check "split DB, the new one: configured" contains "\"$DB\"" ov_cc/config.json
check "split DB, the new one: with its state" [ "$STATE" = "$(cat "$DB"/state.json)" ]
check "split DB, the new one: its login" \
    [ "$LOGIN" = "$(sha256sum < "$DB"/auth/ov_vocs/config.json)" ]
check "split DB, the new one: the login which is only in the other one" \
    test -s "$DB"/auth/ov_services/config.json
check "split DB, the new one: of ov_cc" \
    [ -z "$(find "$DB" ! -user openvocs -print)" ]
restore_db

# --- 4.6.9, then with another name: the configuration names the new DB, which
# has the logins of the services only. The real one is where it was.

split_db
sed -i "s#\"/etc/openvocs/ov_cc\"#\"$DB\"#" ov_cc/config.json
for RUN in package full; do
    BEFORE_DB="$(sha256sum "$DB"/state.json "$DB"/auth/ov_vocs/config.json)"
    if [ "$RUN" = package ]; then cc; else PATH="$STUB:$PATH" run OK "$NAME"; fi
    check "DB not used, $RUN: told" contains "there is another DB of ov_cc" "$LOG"
    check "DB not used, $RUN: it stays" [ "$LOCALHOST" = "$(localhost_of ov_cc)" ]
    check "DB not used, $RUN: the other one too" \
        [ "$BEFORE_DB" = "$(sha256sum "$DB"/state.json \
            "$DB"/auth/ov_vocs/config.json)" ]
done
check "DB not used: what is told works" follow "to use it:" "If you do not"
used_db "DB not used"
# (the full run created it anew, with a new password)
check "DB not used: the services log in" password_is ov_services \
    "$(cat services/password)" "$DB"/auth/ov_services/config.json
cc
check "DB not used: nothing told any more" not_contains "another DB" "$LOG"
restore_db

# another path in the configuration: up to its operator
cp -a "$DB"/auth ov_cc/auth
echo '{}' > ov_cc/auth/localhost/config.json
sed -i "s#\"$DB\"#\"/srv/mine\"#" ov_cc/config.json
cc
check "DB of the operator: nothing told" not_contains "another DB" "$LOG"
check "DB of the operator: nothing removed" test -e ov_cc/auth/localhost/config.json
sed -i "s#\"/srv/mine\"#\"$DB\"#" ov_cc/config.json
restore_db

# --- interrupted while the former DB was removed: its password hashes go, if
# all of it is in the DB used

cp -a "$DB"/auth ov_cc/auth
rm -rf ov_cc/auth/ov_vocs
BEFORE_DB="$(hashes "$DB")"
/usr/lib/openvocs/ov_config_service.sh mixer > "$LOG" 2>&1
check "interrupted removal: left by another package" test -e ov_cc/auth
cc
check "interrupted removal: finished" test ! -e ov_cc/auth
check "interrupted removal: the DB stays" [ "$BEFORE_DB" = "$(hashes "$DB")" ]
check "interrupted removal: told" contains "is removed" "$LOG"

cp -a "$DB"/auth ov_cc/auth
echo '{}' > ov_cc/auth/localhost/config.json
cc
check "a former DB which differs: kept" \
    test -e ov_cc/auth/localhost/config.json -a -e ov_cc/auth/ov_vocs
check "a former DB which differs: how to remove it" \
    contains "sudo rm -r /etc/openvocs/ov_cc/auth" "$LOG"
restore_db

no_stubs
rm -rf /root/stub /root/admin.kept /root/users.kept /root/db.kept \
    /root/password.kept
chmod 0700 /root

# the name of the last run is the one of --service as well
check "the name of the last run is kept" \
    contains "name=$NAME" /var/lib/openvocs-config/parameters

# --- an update from 4.0.3, with all files of ov_cc_vocs at ov_mc_vocs

function move_back() {
    local OLD=/etc/openvocs/ov_mc_vocs
    mkdir -p $OLD/mime $OLD/auth/localhost
    echo "{}" > $OLD/auth/localhost/config.json
    echo state > $OLD/state.json
    echo former > $OLD/format
    echo "# unused" > $OLD/mime/json.mime
    echo mine > $OLD/mine.pem
    mv certificate/* services/password_media ov_cc_vocs/domains $OLD/
    mv $OLD/password_media $OLD/password
    cp -a $OLD/domains/domain.json \
        /var/lib/openvocs-config/_etc_openvocs_ov_mc_vocs_domains_domain.json
    rm -f /var/lib/openvocs-config/_etc_openvocs_ov_cc_vocs_domains_domain.json
    sed -i -e "s#/etc/openvocs/services/password_media#$OLD/password#" \
        -e "s#/etc/openvocs/ov_cc_vocs/domains#$OLD/domains#" \
        -e "s#/etc/openvocs/certificate/#$OLD/#" \
        -e "s#/var/lib/openvocs/ov_cc_vocs\"#$OLD\"#" \
        ov_cc/domains/* $OLD/domains/* /var/lib/openvocs/ov_cc/config_store*.json \
        /var/lib/openvocs-config/_etc_*
    # as ov_cc may write it
    sed -i 's#/etc/openvocs/ov_mc_vocs#\\/etc\\/openvocs\\/ov_mc_vocs#' \
        /var/lib/openvocs/ov_cc/config_store.json
}

# all but the backups
function config_state() {
    find /etc/openvocs /var/lib/openvocs/ov_cc /var/lib/openvocs-config \
        -type f ! -path '*/backup/*' ! -name mine.pem -print0 | sort -z |
        xargs -0 sha256sum
}

# (as the last run would have left it, it was removed above)
cp -a ov_cc_vocs/domains/domain.json \
    /var/lib/openvocs-config/_etc_openvocs_ov_cc_vocs_domains_domain.json
BEFORE="$(config_state)"
move_back
check "the former paths are used" contains ov_mc_vocs ov_cc/domains/domain.json
run OK "$NAME"
check "the former files are moved, nothing else changes" \
    [ "$BEFORE" = "$(config_state)" ]
check "the former directory is gone" test ! -e ov_mc_vocs
check "the file format is next to the DB" \
    contains former /var/lib/openvocs/ov_cc_vocs/format
rm -f /var/lib/openvocs/ov_cc_vocs/format
check "nothing names it" not_contains "still name it" "$LOG"
check "the users of the vocs are moved" \
    owner /var/lib/openvocs/ov_cc_vocs/state.json openvocs:600
check "and the files of the operator" contains mine ov_cc_vocs/mine.pem
rm -rf ov_cc_vocs/mine.pem /var/lib/openvocs/ov_cc_vocs/*

# --- an update from 4.0.3, with the config of the services as JSON

INITIAL=/var/lib/openvocs-config/_etc_openvocs_config
NEW="$(cat config.yaml)"
echo '{"control" : {}}' > config.json
cp config.json $INITIAL.json
rm -f config.yaml $INITIAL.yaml
run OK "$NAME"
check "the former config is replaced by YAML" [ "$NEW" = "$(cat config.yaml)" ]
check "and gone" test ! -e config.json

echo '{"control" : {"name" : "mine"}}' > config.json
echo '{"control" : {}}' > $INITIAL.json
rm -f config.yaml $INITIAL.yaml
run OK "$NAME"
check "a changed one is kept" contains mine config.yaml
check "with the new one to compare" [ "$NEW" = "$(cat $INITIAL.yaml)" ]
cp $INITIAL.yaml config.yaml

# --- other parameters

OV_STUN_HOST=stun.test run OK "$NAME"
check "other parameters" contains 1445 ov_cc/config.json
check "STUN" contains stun.test /var/lib/openvocs/ov_cc/config_store.json
check "the former ones are kept" \
    grep -rqF 9445 /var/lib/openvocs-config/backup

# --- the recorder

SETUP_RECORDER=yes OV_STUN_HOST=stun.test run OK "$NAME"
check "recorder" contains '"port" : 11604' recorder/config.json
check "plugin of the recorder" contains ov_recorder_plugin \
    /var/lib/openvocs/ov_cc/config_store.json
check "the recorder is told" contains "ov_recorder@1" "$LOG"
BEFORE="$(state)"
SETUP_RECORDER=yes OV_STUN_HOST=stun.test run OK "$NAME"
check "the recorder again changes nothing" unchanged "$BEFORE"
OV_STUN_HOST=stun.test run OK "$NAME"
check "without the recorder its plugin is gone" not_contains ov_recorder_plugin \
    /var/lib/openvocs/ov_cc/config_store.json

# --- something fails

BEFORE="$(state)"
rm services/password
mv /usr/bin/ov_password /usr/bin/ov_password.gone
OV_STUN_HOST=stun.test run FAILS "$NAME"
check "no password without its user" test ! -e services/password
mv /usr/bin/ov_password.gone /usr/bin/ov_password
check "owner after an error" owner ov_cc/config.json root:640
OV_STUN_HOST=stun.test run OK "$NAME"
check "created by the next run" test -s services/password

# --- a link of somebody who took over a service

echo secret > /root/target
rm ov_cc/config.json
ln -s /root/target ov_cc/config.json
OV_STUN_HOST=other.test run OK "$NAME"
check "no link is followed" contains secret /root/target
check "the link is replaced" test ! -L ov_cc/config.json

# A directory replaced by a link of openvocs (the state is its directory):
# nothing is written there, its mode stays
mkdir -m 0755 /root/elsewhere
mv /var/lib/openvocs/license /root/license.kept
ln -s /root/elsewhere /var/lib/openvocs/license
chown -h openvocs:openvocs /var/lib/openvocs/license
OV_STUN_HOST=other.test run FAILS "$NAME"
check "no directory link of openvocs is followed" \
    [ -z "$(ls -A /root/elsewhere)" ]
check "nor its mode changed" owner /root/elsewhere root:755
check "the link is told" contains "(a link?)" "$LOG"
rm /var/lib/openvocs/license
mv /root/license.kept /var/lib/openvocs/license

# A top directory replaced by a link: only root can (/var/lib is root's), it is
# followed (see real_dir of ov_config.sh), what is there is root's only
mv /var/lib/openvocs-config /root/elsewhere/ov_config
ln -s /root/elsewhere/ov_config /var/lib/openvocs-config
OV_STUN_HOST=other.test run OK "$NAME"
check "a link of root is followed" test -s /root/elsewhere/ov_config/parameters
check "what is there is root's" owner /root/elsewhere/ov_config/parameters root:600
rm /var/lib/openvocs-config
mv /root/elsewhere/ov_config /var/lib/openvocs-config
rmdir /root/elsewhere

# --- a name which is at the loopback, as installers write it to /etc/hosts:
# nobody else reaches the web servers and the ICE proxy

# at ADDRESS...: getent tells these for each name
function at() {
    printf '%s\n' "$@" > "$STUB/addresses"
    stub getent << 'EOF_STUB'
[ "$1" = ahosts ] || exec "$REAL" "$@"
sed "s/\$/ STREAM $2/" "$(dirname "$0")/addresses"
EOF_STUB
}

mkdir -p "$STUB"
at 127.0.1.1
PATH="$STUB:$PATH" OV_STUN_HOST=other.test run OK "$NAME"
check "a name at the loopback is told" \
    contains "WARNING: $NAME is 127.0.1.1 at this host" "$LOG"
at ::1 192.0.2.7
PATH="$STUB:$PATH" OV_STUN_HOST=other.test run OK "$NAME"
check "one at the loopback of IPv6 as well" contains "WARNING: $NAME is ::1 at" "$LOG"
at 192.0.2.7
PATH="$STUB:$PATH" OV_STUN_HOST=other.test run OK "$NAME"
check "one at a network address is not" not_contains "at this host, an address" "$LOG"
stub getent <<< 'exit 2'
PATH="$STUB:$PATH" OV_STUN_HOST=other.test run OK "$NAME"
check "nor one without an address" not_contains "at this host, an address" "$LOG"
at 127.0.1.1
PATH="$STUB:$PATH" run OK --service mixer "$NAME"
check "nor for a service nobody else has to reach" \
    not_contains "at this host, an address" "$LOG"
rm -rf "${STUB:?}"
hash -r

# --- it works

echo "127.0.0.2 $NAME" >> /etc/hosts
ov_cc -c /etc/openvocs/ov_cc/config.json > "$LOG.cc" 2>&1 &
CC=$!
ov_cc_vocs -c /etc/openvocs/config.yaml > "$LOG.vocs" 2>&1 &
VOCS=$!

for _ in $(seq 60); do
    grep -q "users, roles and loops of the control in use" "$LOG.vocs" && break
    sleep 0.5
done

check "the vocs gets its users" \
    contains "users, roles and loops of the control in use" "$LOG.vocs"

kill "$VOCS" "$CC"
wait "$VOCS" "$CC" || true

# --- the units. Nothing of openvocs runs systemd here, but a unit it would refuse, or
# a setting it does not know and ignores, is a finding. The images of the CI have no
# systemd: installed now, as what is above has to work without it

command -v systemd-analyze > /dev/null 2>&1 ||
    bash "$SCRIPTS/ci_packages.sh" units > "$LOG" 2>&1 || cat "$LOG"
check "systemd-analyze is installed" command -v systemd-analyze
# (warnings do not change its exit code without --recursive-errors. no: those of
# other units of the system are none of openvocs)
check "units" systemd-analyze verify --man=no --recursive-errors=no \
    /usr/lib/systemd/system/openvocs.target /usr/lib/systemd/system/ov_cc*

[ "$failed" = 0 ] || tail -n 40 "$LOG.cc" "$LOG.vocs"
exit "$failed"
