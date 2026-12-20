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
#
#       Builds the packages of the distribution (.deb or .rpm): openvocs-common,
#       one per service, openvocs, and the SBOM (make sbom). Installs them
#       without the development packages: are its dependencies complete?
#
#       For a container, which is thrown away: the compiler and the development
#       packages are removed, and openvocs is installed.
#
#       scripts/ci_package.sh
#
#       CI_JOBS             processes used to build (default 4)
#       CI_PIPELINE_IID     build id of the package (default 0)
#
#       ------------------------------------------------------------------------

set -eu

if [ "${CI:-}" != "true" ]; then
    echo "$0 changes the packages of the system: only with CI=true"
    exit 1
fi

cd "$(dirname "${BASH_SOURCE[0]}")/.."

# shellcheck disable=SC1091
. /etc/os-release
# shellcheck disable=SC1091
source ./env.sh > /dev/null

case "$ID" in
    debian | ubuntu) type=deb ;;
    *) type=rpm ;;
esac

# the number of the pipeline is the build id of the package
echo 0 > .ov_build_id.txt

# reproducible: the time of the commit for the binaries (makefile_version.mk)
# and the files of the packages (dpkg-deb, rpmbuild), not the one of the build
SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git log -1 --format=%ct)}"
export SOURCE_DATE_EPOCH
options=(OV_BUILD_MODE=STRIP OV_VERSION_BUILD_ID="${CI_PIPELINE_IID:-0}")

rm -f build/*."$type"
make -j "${CI_JOBS:-4}" build "${options[@]}"
make "$type" "${options[@]}"

# of the build just packaged, needs readelf: before the packages are removed
rm -f build/*.cdx.json
make sbom "${options[@]}"

unset LD_LIBRARY_PATH
scripts/ci_packages.sh remove

# what the installation tells, it ends up in the logs of apt and zypper
INSTALL_LOG="$(mktemp)"

if [ "$type" = "deb" ]; then

    for f in ./build/*.deb; do dpkg --info "$f"; done
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends ./build/*.deb \
        > "$INSTALL_LOG" 2>&1 || { cat "$INSTALL_LOG"; exit 1; }

else

    rpm -qp --info ./build/*.rpm
    rpm -qp --requires ./build/*.rpm
    # the packages of the build are not signed; the ones of the repositories
    # are checked as always
    zypper --non-interactive install --allow-unsigned-rpm --no-recommends \
        ./build/*.rpm > "$INSTALL_LOG" 2>&1 || { cat "$INSTALL_LOG"; exit 1; }
fi
cat "$INSTALL_LOG"

failed=0

ADMIN_PASSWORD_FILE=/var/lib/openvocs-config/admin_password
if [ ! -s "$ADMIN_PASSWORD_FILE" ]; then
    echo "NO PASSWORD OF ADMIN IN $ADMIN_PASSWORD_FILE"
    failed=1
elif grep -qF -- "$(cat "$ADMIN_PASSWORD_FILE")" "$INSTALL_LOG"; then
    echo "THE INSTALLATION SHOWS THE PASSWORD OF ADMIN"
    failed=1
fi

# owner_is PACKAGE FILE: each file is part of the package it belongs to (of
# none: PACKAGE is "")
function owner_is() {

    local OWNER

    if [ "$type" = "deb" ]; then
        OWNER="$(dpkg -S "$2" 2> /dev/null | sed 's/:.*//')" || true
    else
        OWNER="$(rpm -qf --qf '%{NAME}' "$2" 2> /dev/null)" || OWNER=""
    fi

    if [ "$OWNER" != "$1" ]; then
        echo "$2 SHOULD BE PART OF ${1:-NO PACKAGE}: $OWNER"
        failed=1
    fi
}

owner_is openvocs-common /usr/lib/libov_encryption2.so
owner_is openvocs-common /usr/bin/ov_password
owner_is openvocs-common /etc/openvocs/ov_config.sh
owner_is openvocs-common /usr/lib/systemd/system/openvocs.target
owner_is openvocs-common /usr/lib/openvocs/ov_relink_units.sh
owner_is openvocs-cc /usr/bin/ov_cc
owner_is openvocs-cc /usr/lib/systemd/system/ov_cc.service
owner_is openvocs-cc /usr/share/openvocs/ov_cc/auth/localhost/config.json
owner_is openvocs-vocs /usr/bin/ov_cc_vocs
owner_is openvocs-vocs /srv/openvocs/HTML/index.html
owner_is openvocs-vocs /srv/openvocs/HTML/config_vocs.js
owner_is openvocs-ice-proxy /usr/lib/systemd/system/ov_cc_ice_proxy.service
owner_is openvocs-mixer /usr/lib/systemd/system/ov_cc_mixer@.service
owner_is openvocs-vad /usr/bin/ov_cc_vad
owner_is openvocs-interconnect /usr/lib/systemd/system/ov_cc_interconnect_mixer.target

# The units are the ones of the packages, /etc/systemd/system is the one of
# the admin (its units override them)
for f in /etc/systemd/system/openvocs.target /etc/systemd/system/ov_cc*; do
    if [ -e "$f" ]; then
        echo "A UNIT IN /etc/systemd/system: $f"
        failed=1
    fi
done

# Up to 4.5.4 the units were in /etc/systemd/system: the links of an enabled
# one point to the file which is gone, enabled again they point to the new one.
# Without systemd (a container) a systemctl of the test tells what it is asked.
OLD_LINK=/etc/systemd/system/multi-user.target.wants/ov_cc.service
mkdir -p "$(dirname "$OLD_LINK")"
ln -sfn /etc/systemd/system/ov_cc.service "$OLD_LINK"
STUB=""
if ! command -v systemctl > /dev/null 2>&1; then
    STUB="$(mktemp -d)"
    printf '#!/bin/sh\necho "$*" >> "%s/calls"\n' "$STUB" > "$STUB/systemctl"
    chmod 0755 "$STUB/systemctl"
fi
PATH="${STUB:+$STUB:}$PATH" /usr/lib/openvocs/ov_relink_units.sh \
    ov_cc.service ov_cc_vad.service
if [ -n "$STUB" ]; then
    if [ "$(cat "$STUB/calls" 2> /dev/null)" != "reenable -q ov_cc.service" ]; then
        echo "AN ENABLED UNIT OF 4.5.4 IS NOT ENABLED AGAIN: $(cat "$STUB/calls")"
        failed=1
    fi
    rm -rf "${STUB:?}"
else
    if [ "$(readlink -f "$OLD_LINK")" != "$(readlink -f /usr/lib/systemd/system/ov_cc.service)" ]; then
        echo "THE LINK OF AN ENABLED UNIT OF 4.5.4 IS NOT RENEWED: $(readlink "$OLD_LINK")"
        failed=1
    fi
    if [ -e /etc/systemd/system/multi-user.target.wants/ov_cc_vad.service ]; then
        echo "A UNIT WHICH WAS NOT ENABLED IS ENABLED"
        failed=1
    fi
    systemctl disable -q ov_cc.service > /dev/null 2>&1 || true
fi
rm -f "$OLD_LINK"

# A template is enabled per instance (systemctl enable name@1.service): each
# link of an instance to the former template file is renewed, once per
# instance, the bare template and any other link are left alone.
T=ov_relink_test
OLD_DIR=/etc/systemd/system
mkdir -p "$OLD_DIR/multi-user.target.wants" "$OLD_DIR/openvocs.target.wants"
printf '[Service]\nExecStart=/bin/true\n[Install]\nWantedBy=multi-user.target\n' \
    > "/usr/lib/systemd/system/$T@.service"
ln -sfn "$OLD_DIR/$T@.service" "$OLD_DIR/multi-user.target.wants/$T@1.service"
ln -sfn "$OLD_DIR/$T@.service" "$OLD_DIR/openvocs.target.wants/$T@1.service"
ln -sfn "$OLD_DIR/$T@.service" "$OLD_DIR/multi-user.target.wants/$T@b.service"
ln -sfn "$OLD_DIR/$T@.service" "$OLD_DIR/multi-user.target.wants/$T@.service"
ln -sfn "/usr/lib/systemd/system/$T@.service" \
    "$OLD_DIR/multi-user.target.wants/$T@new.service"
STUB=""
if ! command -v systemctl > /dev/null 2>&1; then
    STUB="$(mktemp -d)"
    printf '#!/bin/sh\necho "$*" >> "%s/calls"\n' "$STUB" > "$STUB/systemctl"
    chmod 0755 "$STUB/systemctl"
fi
PATH="${STUB:+$STUB:}$PATH" /usr/lib/openvocs/ov_relink_units.sh "$T@.service"
if [ -n "$STUB" ]; then
    EXPECTED="$(printf 'reenable -q %s\nreenable -q %s' \
        "$T@1.service" "$T@b.service")"
    if [ "$(cat "$STUB/calls" 2> /dev/null)" != "$EXPECTED" ]; then
        echo "THE ENABLED INSTANCES OF 4.5.4 ARE NOT ENABLED AGAIN: $(cat "$STUB/calls")"
        failed=1
    fi
    rm -rf "${STUB:?}"
else
    for i in 1 b; do
        LINK="$OLD_DIR/multi-user.target.wants/$T@$i.service"
        if [ "$(readlink -f "$LINK")" != "/usr/lib/systemd/system/$T@.service" ]; then
            echo "THE LINK OF AN ENABLED INSTANCE OF 4.5.4 IS NOT RENEWED: $LINK"
            failed=1
        fi
    done
    systemctl disable -q "$T@1.service" "$T@b.service" > /dev/null 2>&1 || true
fi

# the former template file still there is the one of the admin: left alone
printf '[Service]\nExecStart=/bin/true\n' > "$OLD_DIR/$T@.service"
ln -sfn "$OLD_DIR/$T@.service" "$OLD_DIR/multi-user.target.wants/$T@2.service"
STUB="$(mktemp -d)"
printf '#!/bin/sh\necho "$*" >> "%s/calls"\n' "$STUB" > "$STUB/systemctl"
chmod 0755 "$STUB/systemctl"
PATH="$STUB:$PATH" /usr/lib/openvocs/ov_relink_units.sh "$T@.service"
if [ -e "$STUB/calls" ]; then
    echo "AN INSTANCE OF A TEMPLATE OF THE ADMIN IS ENABLED AGAIN: $(cat "$STUB/calls")"
    failed=1
fi
rm -rf "${STUB:?}"
rm -f "$OLD_DIR/$T@.service" "$OLD_DIR"/*.wants/"$T"@*.service \
    "/usr/lib/systemd/system/$T@.service"

# The DB of ov_cc is no file of a package: an update would create again what
# ov_cc removed from it (ov_config.sh copies the example DB)
if [ ! -s /var/lib/openvocs/ov_cc/db/auth/localhost/config.json ]; then
    echo "NO EXAMPLE DB OF OV_CC"
    failed=1
fi
owner_is "" /var/lib/openvocs/ov_cc/db/auth/localhost/config.json

for f in /usr/bin/ov_cc /usr/bin/ov_cc_vocs /usr/bin/ov_cc_log /usr/lib/libov_encryption2.so; do
    if [ ! -e "$f" ]; then
        echo "NOT WITHIN THE PACKAGE: $f"
        failed=1
    fi
done

for f in /usr/bin/ov_* /usr/lib/libov_*.so; do
    if ldd "$f" | grep "not found"; then
        echo "MISSING LIBRARIES: $f"
        failed=1
    fi
done

# ov_config.sh, and what it created
bash "$PWD/scripts/ci_ov_config.sh" || failed=1

[ "$failed" = 0 ] && echo "[CI     ] package: installed on $PRETTY_NAME"
exit $failed
