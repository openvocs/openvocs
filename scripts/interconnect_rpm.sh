#!/usr/bin/env bash

function usage() {

    echo
    echo "Usage:"
    echo "$0 version minor patch buildnumber"
    echo

    exit 1

}

if [ -z "${1:-}" ] || [ -z "${2:-}" ] || [ -z "${3:-}" ] || [ -z "${4:-}" ]; then
    usage
fi

if [ -z "${OPENVOCS_ROOT:-}" ] || [ ! -d "$OPENVOCS_ROOT/build/localdist" ]; then
    echo "OPENVOCS_ROOT (source env.sh) with build/localdist (make localdist)" \
        "is needed" >&2
    exit 1
fi

set -eu

ARCH="$(uname -m)"
RPM_BUILD_DIR="$OPENVOCS_ROOT/build/rpmbuild_ic"
cd "$OPENVOCS_ROOT/build" || exit 1
rm -rf -- "$RPM_BUILD_DIR"

BASE_NAME="openvocs-interconnect-$1.$2.$3"
RPM_BASE_NAME="$BASE_NAME.$ARCH"
LIC="$RPM_BUILD_DIR/$BASE_NAME"

mkdir -p "$LIC/etc/openvocs/"
mkdir -p "$LIC/usr/lib/systemd/system"
mkdir -p "$RPM_BUILD_DIR"/{BUILD,RPMS,SRPMS,SPECS,SOURCES}
cp -R localdist/etc/openvocs/ov_cc_interconnect "$LIC/etc/openvocs"
for UNIT in ov_cc_interconnect.service ov_cc_interconnect.target \
    ov_cc_interconnect_mixer.target ov_cc_interconnect_mixer@.service; do
    cp "localdist/usr/lib/systemd/system/$UNIT" "$LIC/usr/lib/systemd/system"
done

mkdir -p "$LIC/usr/bin"
cp localdist/usr/bin/ov_cc_interconnect "$LIC/usr/bin"

# (libov_interconnect$(OV_EDITION) is one of the libraries of openvocs, as in
# the .deb openvocs-common: not here, its files would conflict)

cd "$RPM_BUILD_DIR" || exit 1

tar cf - "$BASE_NAME" | gzip > "SOURCES/$RPM_BASE_NAME.tar.gz"

cat  << EOM > SPECS/openvocs-interconnect.spec
Name:      openvocs-interconnect
Version:   $1.$2.$3
Release:   $4
Summary:   The Openvocs interconnection module
License:   Apache
URL:       https://openvocs.net
Source0:   $RPM_BASE_NAME.tar.gz
Requires:  openvocs

%description

%prep
%setup -q

%build
%install
rm -rf \$RPM_BUILD_ROOT
mkdir -p \$RPM_BUILD_ROOT
cp -r . \$RPM_BUILD_ROOT

%post
/usr/bin/systemctl daemon-reload

%clean
rm -rf \$RPM_BUILD_ROOT

%files
%dir /etc/openvocs
%config /etc/openvocs/ov_cc_interconnect
/usr/bin/ov_cc_interconnect
/usr/lib/systemd/system/ov_cc_interconnect.service
/usr/lib/systemd/system/ov_cc_interconnect.target
/usr/lib/systemd/system/ov_cc_interconnect_mixer.target
/usr/lib/systemd/system/ov_cc_interconnect_mixer@.service

%changelog

EOM

rpmbuild --define "_topdir $RPM_BUILD_DIR" --define "debug_package %{nil}" -bb "$RPM_BUILD_DIR/SPECS/openvocs-interconnect.spec"

mv "$RPM_BUILD_DIR/RPMS/$ARCH"/*.rpm "$OPENVOCS_ROOT/build"
