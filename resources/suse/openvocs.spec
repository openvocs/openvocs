#
# spec file for package openvocs
#
# Copyright (c) 2023 SUSE LLC
#
# All modifications and additions to the file contributed by third parties
# remain the property of their copyright owners, unless otherwise agreed
# upon. The license for this file, and modifications and additions to the
# file, is the same license as for the pristine package itself (unless the
# license for the pristine package is not an Open Source License, in which
# case the license is the MIT License). An "Open Source License" is a
# license that conforms to the Open Source Definition (Version 1.9)
# published by the Open Source Initiative.

# Please submit bugfixes or comments via https://bugs.opensuse.org/
#


# what keeps the configuration, see there
%include %{ov_config_inc}

# the units of the packages (/etc/systemd/system is the one of the admin), where
# makefile_localdist.mk puts them; without the macros of systemd as well
%{!?_unitdir:%global _unitdir /usr/lib/systemd/system}

Name:           openvocs
Version:        @OV_VERSION@
Release:        @OV_BUILD_ID@
Summary:        The Openvocs Audio Conferencing Core: all services.
License:        Apache-2.0
URL:            https://openvocs.org
Source0:        openvocs-@OV_VERSION@.tar.gz
Requires:       openvocs-common = %{version}-%{release}
Requires:       openvocs-cc = %{version}-%{release}
Requires:       openvocs-vocs = %{version}-%{release}
Requires:       openvocs-ice-proxy = %{version}-%{release}
Requires:       openvocs-mixer = %{version}-%{release}
Requires:       openvocs-vad = %{version}-%{release}
Requires:       openvocs-merge = %{version}-%{release}
Requires:       openvocs-interconnect = %{version}-%{release}
Requires(pre):  gawk
# Up to 4.4.2: the units of systemd and the configuration
Obsoletes:      openvocs-services < %{version}-%{release}
Provides:       openvocs-services = %{version}-%{release}
Obsoletes:      openvocs-config < %{version}-%{release}
Provides:       openvocs-config = %{version}-%{release}

%description
Openvocs is an open-source voice communication and audio conferencing core.
This installs openvocs-common and the package of each service, each one may
be installed on its own as well.

%package common
Summary:        Common part of openvocs: libraries, tools and ov_config.sh
# The libraries needed are found by rpmbuild (by their sonames): their packages
# have other names in each version of Leap. What is listed here is what
# ov_config.sh and the scripts below run.
Requires:       /usr/bin/openssl, bash, coreutils, diffutils, findutils, grep, sed
Requires:       util-linux, gawk
Requires(pre):  shadow
# created by %%pre: rpm of Leap 16 asks for them, for a package with a file of them
Provides:       user(openvocs)
Provides:       group(openvocs)
# up to 4.4.2 its files were part of openvocs and openvocs-config
Conflicts:      openvocs < %{version}-%{release}
Conflicts:      openvocs-config < %{version}-%{release}

%description common
The libraries and tools of openvocs, ov_config.sh, the user openvocs and
openvocs.target. The services are packages of their own.

%package cc
Summary:        ov_cc of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}
Conflicts:      openvocs-services < %{version}-%{release}
Conflicts:      openvocs-config < %{version}-%{release}

%description cc
ov_cc: users, roles, loops, and the configuration of the services.

%package vocs
Summary:        ov_cc_vocs of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}
Conflicts:      openvocs-services < %{version}-%{release}
Conflicts:      openvocs-config < %{version}-%{release}

%description vocs
ov_cc_vocs, the server of the web client, and the web client.

%package ice-proxy
Summary:        ov_cc_ice_proxy of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}
Conflicts:      openvocs-services < %{version}-%{release}

%description ice-proxy
ov_cc_ice_proxy, the ICE proxy of the web clients.

%package mixer
Summary:        ov_cc_mixer of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}
Conflicts:      openvocs-services < %{version}-%{release}

%description mixer
ov_cc_mixer, the mixers of the users.

%package vad
Summary:        ov_cc_vad of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}
Conflicts:      openvocs-services < %{version}-%{release}

%description vad
ov_cc_vad, voice activity of the loops.

%package merge
Summary:        ov_cc_merge of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}

%description merge
ov_cc_merge, merges of two loops.

%package interconnect
Summary:        ov_cc_interconnect of openvocs
Requires:       openvocs-common = %{version}-%{release}
Requires:       openvocs-mixer = %{version}-%{release}
Requires(post): openvocs-common = %{version}-%{release}
Conflicts:      openvocs-services < %{version}-%{release}
Conflicts:      openvocs-config < %{version}-%{release}

%description interconnect
ov_cc_interconnect, connects openvocs systems, with mixers of its own.


%prep
%setup -q

%build
%install
rm -rf $RPM_BUILD_ROOT
mkdir -p $RPM_BUILD_ROOT
cp -r . $RPM_BUILD_ROOT

# Up to 4.4.2 openvocs-services had the units. Obsoleted by this package, it is
# removed, and its %%preun stops openvocs.target and ov_cc_interconnect.target:
# what runs before the update is started again at its end (%%posttrans, which
# zypper runs after all packages).
%pre
rm -rf /var/lib/rpm-state/openvocs-units
if rpm -q --quiet openvocs-services && [ -d /run/systemd/system ] &&
    [ -x /usr/bin/systemctl ]; then
    install -d -m 0700 /var/lib/rpm-state/openvocs-units
    /usr/bin/systemctl list-units --plain --no-legend --state=active \
        'openvocs.target' 'ov_cc*' 2>/dev/null | awk '{print $1}' \
        > /var/lib/rpm-state/openvocs-units/active || true
fi

%posttrans
if [ -s /var/lib/rpm-state/openvocs-units/active ]; then
    /usr/bin/systemctl daemon-reload || true
    xargs /usr/bin/systemctl start < /var/lib/rpm-state/openvocs-units/active || true
fi
rm -rf /var/lib/rpm-state/openvocs-units

# the user the services run as, see resources/debian/software/postinst
%pre common
getent group openvocs >/dev/null 2>&1 || groupadd --system openvocs
getent passwd openvocs >/dev/null 2>&1 || \
    useradd --system --gid openvocs --no-create-home \
    --home-dir /nonexistent --shell /usr/sbin/nologin openvocs

%post common
# A link instead of the directory is one of root (/var/lib is root's): what
# it leads to is used as it is (as ov_config.sh does, see real_dir), the
# directories below are created there
if [ -L /var/lib/openvocs ]; then
    [ -d /var/lib/openvocs ] || echo "/var/lib/openvocs is a link to no" \
        "directory: create it, and run ov_config.sh" >&2
else
    install -d -m 0750 -o openvocs -g openvocs /var/lib/openvocs
fi
if [ -d /var/lib/openvocs ]; then
    # the directory is the one of openvocs: whatever is at ./NAME may be
    # swapped for a link meanwhile, so it is changed to and set as ".". The
    # units hide some of them from other services (InaccessiblePaths=-,
    # which skips a missing one): they are there before. recorder and
    # recordings (of ov_recorder) as ov_config.sh creates them, 0700.
    for d in sessions license recorder recordings; do
        (
            cd -P -- /var/lib/openvocs &&
            BASE="$(pwd -P)" &&
            { mkdir "./$d" 2>/dev/null || true; } &&
            cd -P -- "./$d" &&
            [ "$(pwd -P)" = "$BASE/$d" ] &&
            chown openvocs:openvocs . &&
            chmod 0700 .
        ) || echo "/var/lib/openvocs/$d is no directory of its own" \
            "(a link?), it is left as it is" >&2
    done
fi
if [ -L /var/log/openvocs ]; then
    [ -d /var/log/openvocs ] || echo "/var/log/openvocs is a link to no" \
        "directory: create it, and run ov_config.sh" >&2
else
    install -d -m 0750 -o openvocs -g openvocs /var/log/openvocs
fi
if [ -d /var/log/openvocs ]; then
    # the messages of ov_cc (ov_cc_vocs writes to /var/log/openvocs as well)
    (
        cd -P -- /var/log/openvocs &&
        BASE="$(pwd -P)" &&
        { mkdir ./messages 2>/dev/null || true; } &&
        cd -P -- ./messages &&
        [ "$(pwd -P)" = "$BASE/messages" ] &&
        chown openvocs:openvocs . &&
        chmod 0700 .
    ) || echo "/var/log/openvocs/messages is no directory of its own" \
        "(a link?), it is left as it is" >&2
fi
# up to 4.0.3 it was config.json, the units name config.yaml (JSON is YAML)
# root runs ov_config.sh, the services must not be able to replace it (see
# fix_ownership within)
if [ -d /etc/openvocs ] && [ ! -L /etc/openvocs ]; then
    (
        cd -P -- /etc/openvocs
        if [ -f ./config.json ] && [ ! -L ./config.json ] &&
            [ ! -e ./config.yaml ] && [ ! -L ./config.yaml ]; then
            mv -T ./config.json ./config.yaml
        fi
        chown -h root:openvocs .
        chmod 0755 .
        if [ -f ./ov_config.sh ] && [ ! -L ./ov_config.sh ]; then
            chown -h root:root ./ov_config.sh
        fi
    )
fi
/sbin/ldconfig
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%preun common
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop openvocs.target >/dev/null 2>&1 || true
fi

%postun common
/sbin/ldconfig
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

# The DB of ov_cc: of openvocs-config up to 4.4.2, of openvocs-cc of former
# builds of 4.5.0 (of openvocs up to 4.0.3, the DB of ov_cc_vocs was at
# ov_mc_vocs, ov_config.sh moves it). rpm removes the files of the package
# which is removed (or keeps them as .rpmsave): kept and put back, see
# config.inc. No package has them now.
%pre cc
%{ov_config_keep_existing openvocs-cc /etc/openvocs/ov_cc/auth/localhost/config.json /etc/openvocs/ov_cc/auth/localhost/project@localhost/config.json /etc/openvocs/ov_mc_vocs/auth/localhost/config.json /etc/openvocs/ov_mc_vocs/auth/localhost/project@localhost/config.json}

# Up to 4.5.4 the units were in /etc/systemd/system: the links of an enabled
# one point there. After the transaction only: the former file is removed
# after %%post (enabled again then, the links would point to it again).
%posttrans cc
# The DB is at /var/lib/openvocs/ov_cc/db now: %%post moved the one of
# 4.5.7 (ov_config.sh). The copy of %%pre is not put back to /etc then, a
# former DB with the password hashes of that time.
if [ -d /var/lib/openvocs/ov_cc/db/auth ] && [ ! -L /var/lib/openvocs/ov_cc/db ]; then
    rm -rf /var/lib/rpm-state/openvocs-cc/etc/openvocs/ov_cc/auth \
        /var/lib/rpm-state/openvocs-cc/etc/openvocs/ov_mc_vocs/auth
fi
%{ov_config_restore openvocs-cc}
/usr/lib/openvocs/ov_relink_units.sh ov_cc.service || true

%posttrans vocs
/usr/lib/openvocs/ov_relink_units.sh ov_cc_vocs.service || true

%posttrans common
/usr/lib/openvocs/ov_relink_units.sh openvocs.target || true

%posttrans ice-proxy
/usr/lib/openvocs/ov_relink_units.sh ov_cc_ice_proxy.service || true

%posttrans mixer
/usr/lib/openvocs/ov_relink_units.sh ov_cc_mixer.target || true

%posttrans vad
/usr/lib/openvocs/ov_relink_units.sh ov_cc_vad.service || true

%posttrans interconnect
/usr/lib/openvocs/ov_relink_units.sh ov_cc_interconnect.service \
    ov_cc_interconnect.target ov_cc_interconnect_mixer.target || true

%post cc
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi
# modules of the page of ov_cc which were installed before (the page works
# without them, the installation goes on)
/usr/lib/openvocs/ov_cc_modules.sh || \
    echo "openvocs: WARNING: the modules of the page of ov_cc were not" \
        "added, run /usr/lib/openvocs/ov_cc_modules.sh" >&2
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh cc || true

%preun cc
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc.service >/dev/null 2>&1 || true
fi

%postun cc
if [ "$1" -eq 0 ]; then
    rm -f /srv/openvocs/ov_cc/modules/modules.json
fi
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%post vocs
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh vocs || true

%preun vocs
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc_vocs.service >/dev/null 2>&1 || true
fi

%postun vocs
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%post ice-proxy
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh ice_proxy || true

%preun ice-proxy
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc_ice_proxy.service >/dev/null 2>&1 || true
fi

%postun ice-proxy
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%post mixer
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh mixer || true

%preun mixer
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc_mixer.target >/dev/null 2>&1 || true
fi

%postun mixer
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%post vad
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh vad || true

%preun vad
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc_vad.service >/dev/null 2>&1 || true
fi

%postun vad
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%post merge
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh merge || true

%preun merge
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc_merge.service >/dev/null 2>&1 || true
fi

%postun merge
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%post interconnect
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true

    # enabled with a former version: ov_cc_interconnect.target has to start it too
    if systemctl is-enabled -q ov_cc_interconnect_mixer.target 2>/dev/null; then
        systemctl enable -q ov_cc_interconnect_mixer.target || true
    fi
fi
# the default configuration, only if there is none (it does not fail)
/usr/lib/openvocs/ov_config_service.sh interconnect || true

%preun interconnect
if [ "$1" -eq 0 ] && [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl stop ov_cc_interconnect.target ov_cc_interconnect_mixer.target >/dev/null 2>&1 || true
fi

%postun interconnect
if [ -d /run/systemd/system ] && [ -x /usr/bin/systemctl ]; then
    /usr/bin/systemctl daemon-reload || true
fi

%clean
rm -rf $RPM_BUILD_ROOT

# the meta package: no files
%files

%files common
/usr/bin/ov_domain_config_verify
/usr/bin/ov_ldap_user_import
/usr/bin/ov_ldap_role_import
/usr/bin/ov_cc_log
/usr/bin/ov_password
/usr/bin/ov_rtp_cli
/usr/bin/ov_test_mc
/usr/bin/ov_mc_cli
/usr/bin/ov_stun_client
/usr/bin/ov_stun_server
/usr/bin/ov_mc_socket_debug
/usr/bin/ov_interconnect_command
# (of scripts/copyright.sh. Each other package needs this one. Not in
# /usr/share/doc: an installation without documentation would not have it)
%dir /usr/share/licenses/openvocs-common
%license /usr/share/licenses/openvocs-common/copyright
/usr/lib/libov_*.so*
%dir /usr/lib/openvocs
/usr/lib/openvocs/ov_cc_modules.sh
/usr/lib/openvocs/ov_config_service.sh
/usr/lib/openvocs/ov_relink_units.sh
%{_unitdir}/openvocs.target
# The owners ov_config.sh gives them: rpm sets them again at an update, an
# existing configuration is not changed by that (see fix_ownership there).
%dir %attr(0755,root,openvocs) /etc/openvocs
%attr(0755,root,root) /etc/openvocs/ov_config.sh
%dir %attr(0750,root,openvocs) /etc/openvocs/services
%dir %attr(0750,root,openvocs) /etc/openvocs/certificate
%dir /srv/openvocs

%files cc
/usr/bin/ov_cc
%{_unitdir}/ov_cc.service
/srv/openvocs/ov_cc
# ov_cc writes its DB there, the directory auth is not part of the package:
# ov_cc replaces it with one of its own, and removes what was removed at ov_cc.
# A file of the package would come back with each update (rpm creates a
# missing %%config again). ov_config.sh copies the example DB there for an
# ov_cc without configuration and DB.
%dir %attr(0750,root,openvocs) /etc/openvocs/ov_cc
%dir %attr(0750,root,openvocs) /etc/openvocs/ov_cc/domains
%dir /usr/share/openvocs
/usr/share/openvocs/ov_cc

%files vocs
/usr/bin/ov_cc_vocs
%{_unitdir}/ov_cc_vocs.service
%dir /srv/openvocs/HTML
# (listed twice: %%config of the second one counts, %%exclude would drop it)
/srv/openvocs/HTML/*
%config(noreplace) /srv/openvocs/HTML/config_vocs.js
%dir %attr(0750,root,openvocs) /etc/openvocs/ov_cc_vocs
%dir %attr(0750,root,openvocs) /etc/openvocs/ov_cc_vocs/domains

%files ice-proxy
/usr/bin/ov_cc_ice_proxy
%{_unitdir}/ov_cc_ice_proxy.service

%files mixer
/usr/bin/ov_cc_mixer
%{_unitdir}/ov_cc_mixer.target
%{_unitdir}/ov_cc_mixer@.service

%files vad
/usr/bin/ov_cc_vad
%{_unitdir}/ov_cc_vad.service

%files merge
/usr/bin/ov_cc_merge
%{_unitdir}/ov_cc_merge.service

%files interconnect
/usr/bin/ov_cc_interconnect
%{_unitdir}/ov_cc_interconnect.service
%{_unitdir}/ov_cc_interconnect.target
%{_unitdir}/ov_cc_interconnect_mixer.target
%{_unitdir}/ov_cc_interconnect_mixer@.service
%dir %attr(0750,root,openvocs) /etc/openvocs/ov_cc_interconnect

%changelog
