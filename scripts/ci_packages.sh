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
#       Installs what is needed to build and to test openvocs, for the
#       distributions of the CI: Debian, Ubuntu and openSUSE Leap. As root, see
#       .gitlab-ci.yml and resources/docker/Dockerfile.ci.
#
#       scripts/ci_packages.sh build   to build openvocs and its package, and to
#                                      run the steps plain and smoke of ci.sh
#       scripts/ci_packages.sh conformance
#                                      build, and lame, mpg123 and the AMR-WB
#                                      libraries of the step conformance
#                                      (Debian and Ubuntu only)
#       scripts/ci_packages.sh all     for the other steps as well (clang,
#                                      cppcheck, doxygen, lame, mpg123 and
#                                      the AMR-WB libraries of the step
#                                      conformance, ... not for SUSE)
#       scripts/ci_packages.sh units   systemd-analyze, which checks the units of the
#                                      packages. Of no other list: systemctl would
#                                      be there, and what the packages need would be
#                                      installed with it
#       scripts/ci_packages.sh remove  removes the compiler and the development
#                                      packages: are the dependencies of a
#                                      package complete?
#
#       ------------------------------------------------------------------------

set -eu

# shellcheck disable=SC1091
. /etc/os-release

# libc6-dev is only recommended by gcc: with --no-install-recommends it came
# by chance with another package (libsasl2-dev, clang), named here
TOOLS_DEB=(ca-certificates gcc libc6-dev make pkg-config git dpkg-dev
    lsb-release util-linux findutils procps python3 gnupg)

DEV_DEB=(libssl-dev libopus-dev
    libsystemd-dev libldap2-dev libsrtp2-dev)

CHECK_DEB=(clang clang-tidy cppcheck libclang-rt-dev gcovr doxygen shellcheck
    abigail-tools gnupg apt-utils openssh-client)

# The other implementations ov_mp3 and ov_amr_wb are tested against
# (test/conformance): the tests only, openvocs neither builds nor runs with them
CODEC_DEB=(lame mpg123 libopencore-amrwb-dev libvo-amrwbenc-dev)

TOOLS_SUSE=(gcc make pkg-config git rpm-build gzip tar findutils util-linux
    gawk procps python3 gpg2 createrepo_c)

DEV_SUSE=(libopenssl-devel libopus-devel systemd-devel
    libsrtp2-devel openldap2_6-devel)

case "$ID" in

    debian | ubuntu)

        export DEBIAN_FRONTEND=noninteractive

        case "${1:-}" in
            build)
                apt-get update -qq
                apt-get install -y -qq --no-install-recommends \
                    "${TOOLS_DEB[@]}" "${DEV_DEB[@]}"
                ;;
            conformance)
                apt-get update -qq
                apt-get install -y -qq --no-install-recommends \
                    "${TOOLS_DEB[@]}" "${DEV_DEB[@]}" "${CODEC_DEB[@]}"
                ;;
            all)
                apt-get update -qq
                apt-get install -y -qq --no-install-recommends \
                    "${TOOLS_DEB[@]}" "${DEV_DEB[@]}" "${CHECK_DEB[@]}" \
                    "${CODEC_DEB[@]}"
                ;;
            remove)
                # (a pattern for a package which is not known is an error)
                mapfile -t installed < <(dpkg-query -W \
                    -f='${db:Status-Abbrev} ${Package}\n' |
                    sed -nE 's/^ii +(gcc|clang|pkg-config|lib.*-dev)$/\1/p')
                apt-get purge -y -qq --autoremove "${installed[@]}"
                ;;
            units)
                apt-get update -qq
                apt-get install -y -qq --no-install-recommends systemd
                ;;
            *)
                echo "usage: $0 build|conformance|all|units|remove"
                exit 1
                ;;
        esac
        ;;

    opensuse-leap)

        case "${1:-}" in
            build)
                zypper --non-interactive --quiet refresh
                zypper --non-interactive --quiet install --no-recommends \
                    "${TOOLS_SUSE[@]}" "${DEV_SUSE[@]}"
                ;;
            all | conformance)
                echo "$PRETTY_NAME: plain, smoke, e2e and the package only"
                exit 1
                ;;
            remove)
                zypper --non-interactive --quiet remove --clean-deps \
                    gcc pkg-config rpm-build "${DEV_SUSE[@]}"
                ;;
            units)
                zypper --non-interactive --quiet install --no-recommends systemd
                ;;
            *)
                echo "usage: $0 build|conformance|all|units|remove"
                exit 1
                ;;
        esac
        ;;

    *)
        echo "$PRETTY_NAME: not supported, see $0"
        exit 1
        ;;
esac
