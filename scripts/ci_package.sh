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
#       CI_PIPELINE_IID     build id of the package (default 1)
#       OV_GPG_PRIVATE_KEY, OV_GPG_KEY_ID, OV_GPG_PASSPHRASE
#                           the key the packages, SHA256SUMS and the repositories
#                           are signed with (see sign_packages.sh). Without it
#                           they are not signed, which is told; the tag of a line
#                           with long term support (abi/lts_lines) fails then.
#       OV_RELEASE_KEYRING  the published public release key (armored or
#                           binary keyring file, e.g. a CI file variable): the
#                           signed repositories are verified against it
#                           (build_repo.sh --keyring), not only against the key
#                           they export themselves. Set but missing: an error.
#
#       What is delivered is put to dist/<distribution>: the packages, the SBOM,
#       SHA256SUMS of them, the signatures, and the repository if it is signed.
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

# signed or not, told before the build which takes long
SIGNED=0
if [ -n "${OV_GPG_KEY_ID:-}" ] || [ -n "${OV_GPG_PRIVATE_KEY:-}" ]; then
    SIGNED=1
elif [ -n "${CI_COMMIT_TAG:-}" ] && bash scripts/lts_line.sh "$CI_COMMIT_TAG"; then
    echo "[PACKAGE] ERROR: $CI_COMMIT_TAG is a release with long term support, its" \
        "packages have to be signed: OV_GPG_PRIVATE_KEY is not set (a protected" \
        "variable is only there for a protected tag)" >&2
    exit 1
fi

function tell_unsigned() {
    [ "$SIGNED" -eq 0 ] || return 0
    echo "[PACKAGE] ============================================================"
    echo "[PACKAGE] UNSIGNED: no key (OV_GPG_PRIVATE_KEY). These packages are for"
    echo "[PACKAGE] tests, not for a release."
    echo "[PACKAGE] ============================================================"
}
tell_unsigned

# the files of the packages get the rights of the ones of the checkout
scripts/ci.sh rights

# the number of the pipeline is the build id of the package
echo 0 > .ov_build_id.txt

# reproducible: the time of the commit for the binaries (makefile_version.mk)
# and the files of the packages (dpkg-deb, rpmbuild), not the one of the build.
# A copy of the sources without .git knows it from its caller (ci_docker.sh)
if [ -z "${SOURCE_DATE_EPOCH:-}" ] &&
    ! SOURCE_DATE_EPOCH="$(git log -1 --format=%ct 2> /dev/null)"; then
    SOURCE_DATE_EPOCH="$(date +%s)"
    echo "[PACKAGE] no commit here and no SOURCE_DATE_EPOCH: the packages are" \
        "not reproducible"
fi
export SOURCE_DATE_EPOCH
options=(OV_BUILD_MODE=STRIP OV_VERSION_BUILD_ID="${CI_PIPELINE_IID:-1}")

rm -f build/*."$type" build/*."$type".asc build/SHA256SUMS build/SHA256SUMS.asc
rm -rf build/repo dist
make -j "${CI_JOBS:-4}" build "${options[@]}"
make "$type" "${options[@]}"

# the key the repositories are verified against: the published one if given,
# else the one they export (which proves the signatures match it only)
keyring=()
if [ -n "${OV_RELEASE_KEYRING:-}" ]; then
    if [ ! -s "$OV_RELEASE_KEYRING" ]; then
        echo "OV_RELEASE_KEYRING: no key at '$OV_RELEASE_KEYRING'" >&2
        exit 1
    fi
    keyring=(--keyring "$OV_RELEASE_KEYRING")
fi

if [ "$SIGNED" -eq 1 ]; then
    if [ "${#keyring[@]}" -eq 0 ] && [ -n "${CI_COMMIT_TAG:-}" ] &&
        bash scripts/lts_line.sh "$CI_COMMIT_TAG"; then
        echo "[PACKAGE] ERROR: OV_RELEASE_KEYRING is not set: nothing would tell" \
            "that $CI_COMMIT_TAG is signed with another key than the published one" >&2
        exit 1
    fi
    if [ "${#keyring[@]}" -eq 0 ]; then
        echo "[PACKAGE] OV_RELEASE_KEYRING not set: repositories verified" \
            "against the key they export only"
    fi
    if [ "$type" = "deb" ]; then
        bash scripts/build_repo.sh apt \
            --in build --out build/repo/apt \
            --codename "${VERSION_CODENAME:-stable}" \
            --suite "${VERSION_CODENAME:-stable}"
        bash scripts/build_repo.sh verify-apt \
            --repo build/repo/apt --codename "${VERSION_CODENAME:-stable}" \
            ${keyring[@]+"${keyring[@]}"}
    else
        bash scripts/build_repo.sh rpm --in build --out build/repo/rpm
        bash scripts/build_repo.sh verify-rpm --repo build/repo/rpm \
            ${keyring[@]+"${keyring[@]}"}
    fi
fi

# Without a key nothing would tell that rpmsign is not called as this rpm wants
# it, but the tag of a release: a copy of a package is signed with a new key
if [ "$SIGNED" -eq 0 ] && [ "$type" = rpm ]; then
    (
        TRY="$(mktemp -d)"
        trap 'rm -rf -- "${TRY:?}"' EXIT
        mkdir -m 0700 "$TRY/gnupg"
        export GNUPGHOME="$TRY/gnupg"
        gpg --batch --quiet --passphrase '' --quick-generate-key \
            "Test of the job package <test@openvocs.invalid>" rsa3072 sign never
        OV_GPG_PRIVATE_KEY="$(gpg --batch --armor --export-secret-keys)"
        export OV_GPG_PRIVATE_KEY
        gpg --batch --armor --export > "$TRY/key.asc"
        cp build/openvocs-common-[0-9]*.rpm "$TRY/"
        bash scripts/sign_packages.sh sign "$TRY"/*.rpm
        bash scripts/sign_packages.sh verify --keyring "$TRY/key.asc" "$TRY"/*.rpm
        gpgconf --kill gpg-agent || true
    ) || { echo "[PACKAGE] ERROR: packages cannot be signed here" >&2; exit 1; }
    echo "[PACKAGE] a copy signed with a throwaway key is verified"
fi

# of the build just packaged, needs readelf: before the packages are removed
rm -f build/*.cdx.json
make sbom "${options[@]}"

# (again, with the SBOM: those of make deb and make rpm have the packages only)
bash scripts/sign_packages.sh sums build/*."$type" build/*.cdx.json

DELIVERED="dist/${ID#opensuse-}$VERSION_ID"
mkdir -p "$DELIVERED"
for f in build/*."$type" build/*."$type".asc build/*.cdx.json build/SHA256SUMS \
    build/SHA256SUMS.asc build/openvocs-archive-keyring.* build/repo; do
    [ ! -e "$f" ] || cp -a "$f" "$DELIVERED/"
done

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
    if [ "$SIGNED" -eq 1 ]; then
        rpm --import ./build/openvocs-archive-keyring.asc
        zypper --non-interactive install --no-recommends \
            ./build/*.rpm > "$INSTALL_LOG" 2>&1 || { cat "$INSTALL_LOG"; exit 1; }
    else
        # unsigned MR/dev build without release key; repository packages are signed
        zypper --non-interactive install --allow-unsigned-rpm --no-recommends \
            ./build/*.rpm > "$INSTALL_LOG" 2>&1 || { cat "$INSTALL_LOG"; exit 1; }
    fi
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
owner_is openvocs-vocs /srv/openvocs/HTML/lib/ov_config.js
owner_is openvocs-vocs /srv/openvocs/HTML/config_vocs.js
owner_is openvocs-ice-proxy /usr/lib/systemd/system/ov_cc_ice_proxy.service
owner_is openvocs-mixer /usr/lib/systemd/system/ov_cc_mixer@.service
owner_is openvocs-vad /usr/bin/ov_cc_vad
owner_is openvocs-merge /usr/bin/ov_cc_merge
owner_is openvocs-merge /usr/lib/systemd/system/ov_cc_merge.service
owner_is openvocs-interconnect /usr/lib/systemd/system/ov_cc_interconnect_mixer.target

# The licenses: of openvocs, and of what is part of the packages and of others.
# Debian asks for a file in each package, each .rpm needs openvocs-common
if [ "$type" = "deb" ]; then
    COPYRIGHTS=()
    for f in ./build/*.deb; do
        PACKAGE="$(dpkg-deb -f "$f" Package)"
        owner_is "$PACKAGE" "/usr/share/doc/$PACKAGE/copyright"
        COPYRIGHTS+=("/usr/share/doc/$PACKAGE/copyright")
    done
else
    COPYRIGHTS=(/usr/share/licenses/openvocs-common/copyright)
    owner_is openvocs-common "${COPYRIGHTS[0]}"
    if ! rpm -q --licensefiles openvocs-common | grep -xF "${COPYRIGHTS[0]}"; then
        echo "${COPYRIGHTS[0]} IS NO LICENSE FOR rpm"
        failed=1
    fi
fi
for f in "${COPYRIGHTS[@]}"; do
    if ! bash scripts/copyright.sh | cmp - "$f"; then
        echo "THE LICENSES ARE NOT THOSE OF scripts/copyright.sh: $f"
        failed=1
    fi
done

# The pages of the development with the dummy websocket are not shipped
for f in /srv/openvocs/HTML/lib/test /srv/openvocs/HTML/app/vocs/views/loops/index.html \
         /srv/openvocs/HTML/app/vocs/views/auth/index.html; do
    if [ -e "$f" ]; then
        echo "A FILE OF THE DEVELOPMENT IS INSTALLED: $f"
        failed=1
    fi
done

# The directories the units hide from other services (InaccessiblePaths=-,
# which skips a missing one, that a service could create then): there, of
# openvocs only
for d in sessions license recorder recordings; do
    f="/var/lib/openvocs/$d"
    if [ ! -d "$f" ] || [ -L "$f" ] ||
        [ "$(stat -c '%U %a' "$f")" != "openvocs 700" ]; then
        echo "$f SHOULD BE A DIRECTORY OF openvocs, 0700:" \
            "$(stat -c '%F %U %a' "$f" 2> /dev/null || echo missing)"
        failed=1
    fi
done

# the page tells the version of the package
if [ "$type" = "deb" ]; then
    PACKED="$(dpkg-query -W -f '${Version}' openvocs-vocs)"
else
    PACKED="$(rpm -q --qf '%{VERSION}' openvocs-vocs)"
fi
if ! grep -qxF "VERSION_NUMBER = \"${PACKED%%-*}\";" /srv/openvocs/HTML/VERSION.js; then
    echo "/srv/openvocs/HTML/VERSION.js IS NOT THE ONE OF $PACKED:"
    cat /srv/openvocs/HTML/VERSION.js || true
    failed=1
fi

# a service which is installed after openvocs-common: its directories come with
# the owner and mode dpkg gives them
if [ "$type" = "deb" ]; then
    for p in cc:ov_cc vocs:ov_cc_vocs interconnect:ov_cc_interconnect; do
        f="/etc/openvocs/${p#*:}"
        chown root:root "$f"
        chmod 0755 "$f"
        sh "/var/lib/dpkg/info/openvocs-${p%%:*}.postinst" configure > /dev/null 2>&1 || true
        if [ "$(stat -c '%U:%G %a' "$f")" != "root:openvocs 750" ]; then
            echo "$f SHOULD BE OF root:openvocs, 0750: $(stat -c '%U:%G %a' "$f")"
            failed=1
        fi
    done
fi

# /var/lib/openvocs as a link (only root makes one, /var/lib is root's): the
# postinst of openvocs-common creates them where it leads, the link stays
function postinst_common() {
    if [ "$type" = "deb" ]; then
        sh /var/lib/dpkg/info/openvocs-common.postinst configure
    else
        rpm -q --qf '%{POSTIN}' openvocs-common > "$INSTALL_LOG.post"
        sh "$INSTALL_LOG.post" 1
    fi
}
mv -T /var/lib/openvocs /var/lib/openvocs.real
ln -s /var/lib/openvocs.real /var/lib/openvocs
rmdir /var/lib/openvocs.real/license /var/lib/openvocs.real/recorder
postinst_common > /dev/null 2>&1 || {
    echo "THE POSTINST OF openvocs-common FAILS WITH /var/lib/openvocs AS A LINK"
    failed=1
}
for d in license recorder; do
    f="/var/lib/openvocs.real/$d"
    if [ ! -d "$f" ] || [ -L "$f" ] ||
        [ "$(stat -c '%U %a' "$f")" != "openvocs 700" ]; then
        echo "$f SHOULD BE CREATED THROUGH THE LINK /var/lib/openvocs:" \
            "$(stat -c '%F %U %a' "$f" 2> /dev/null || echo missing)"
        failed=1
    fi
done
if [ ! -L /var/lib/openvocs ]; then
    echo "THE LINK /var/lib/openvocs IS REPLACED"
    failed=1
fi
rm /var/lib/openvocs
mv -T /var/lib/openvocs.real /var/lib/openvocs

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

tell_unsigned
[ "$failed" = 0 ] && echo "[CI     ] package: installed on $PRETTY_NAME"
exit $failed
