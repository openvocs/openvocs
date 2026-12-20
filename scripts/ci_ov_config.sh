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

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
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

function no_access() {
    [ -z "$(find /etc/openvocs "$DB" -type f \( -name '*.key' -o -name 'password*' \
        -o -path '*/auth/*.json' \) -perm /077)" ]
}

function not_contains() {
    ! contains "$@"
}

# --- the packages created the default one, ov_config_service.sh

SERVICES="cc vocs ice_proxy mixer vad interconnect"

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

BEFORE="$(state)"
BEFORE_OWNERS="$(owners)"
for S in $SERVICES daemon; do
    /usr/lib/openvocs/ov_config_service.sh "$S" > "$LOG" 2>&1
done
check "packages: an existing configuration stays" unchanged "$BEFORE"
check "packages: and its owners" [ "$BEFORE_OWNERS" = "$(owners)" ]

# what was there keeps its owner, what is created belongs to the services
chown root:root ov_cc_vocs/domains
rm ov_cc_vocs/domains/domain.json
/usr/lib/openvocs/ov_config_service.sh vocs > "$LOG" 2>&1
check "packages: a new file is of the services" \
    owner ov_cc_vocs/domains/domain.json root:640
check "packages: what was there keeps its owner" \
    owner ov_cc_vocs/domains root:755
chown root:openvocs ov_cc_vocs/domains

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
check "the script is the one of root" owner ov_config.sh root:755
check "the directory is the one of root" owner . root:1775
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
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: nothing moved through a link" test -z "$(ls -A /root/elsewhere.db)"
check "4.5.7: it is told" contains "is a link" "$LOG"
rm -f "$DB" && rm -rf /root/elsewhere.db
mkdir -m 0700 "$DB" && chown openvocs:openvocs "$DB"
/usr/lib/openvocs/ov_config_service.sh cc > "$LOG" 2>&1
check "4.5.7: moved once the link is gone" test -s "$DB"/auth/localhost/config.json
rm -f "$DB"/state.json

# --- an update from 4.0.3, with all files of ov_cc_vocs at ov_mc_vocs

function move_back() {
    local OLD=/etc/openvocs/ov_mc_vocs
    mkdir -p $OLD/mime $OLD/auth/localhost
    echo "{}" > $OLD/auth/localhost/config.json
    echo state > $OLD/state.json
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

# a directory replaced by a link: nothing is written there, its mode stays
mkdir -m 0755 /root/elsewhere
mv /var/lib/openvocs-config /root/ov_config.kept
ln -s /root/elsewhere /var/lib/openvocs-config
OV_STUN_HOST=other.test run FAILS "$NAME"
check "no directory link is followed" \
    [ -z "$(ls -A /root/elsewhere)" ]
check "nor its mode changed" owner /root/elsewhere root:755
rm /var/lib/openvocs-config
mv /root/ov_config.kept /var/lib/openvocs-config
rmdir /root/elsewhere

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

if command -v systemd-analyze > /dev/null 2>&1; then
    check "units" systemd-analyze verify --man=no /usr/lib/systemd/system/openvocs.target
fi

[ "$failed" = 0 ] || tail -n 40 "$LOG.cc" "$LOG.vocs"
exit "$failed"
