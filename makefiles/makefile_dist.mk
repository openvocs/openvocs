# -*- Makefile -*-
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
#       The release of the packages (behind the version): the build id and the
#       distribution they are built for. The packages of each distribution are
#       different ones (they depend on its libraries), so their names are.
#
#         Debian 13               X.Y.Z-812~deb13
#         Ubuntu 24.04, 26.04     X.Y.Z-812~ubuntu24.04, X.Y.Z-812~ubuntu26.04
#         openSUSE Leap 16.0      X.Y.Z-812.lp160
#
#       An update works from the names without it (up to 4.6.11), as the version
#       counts first, and after an upgrade of the distribution (deb13 < deb14,
#       ubuntu24.04 < ubuntu26.04, lp160 < lp161). dpkg sorts "~" before the
#       end: X.Y.Z-0~deb13 is less than X.Y.Z, which packages of modules
#       require (>= X.Y.Z). So a build id of 0 (a first build by hand) is 1 here.
#
#       OV_DIST_SUFFIX (make deb OV_DIST_SUFFIX=...) sets another one, or none.
#
#       ------------------------------------------------------------------------

ifndef OV_MAKEFILE_DIST_INCLUDED
OV_MAKEFILE_DIST_INCLUDED := 1

OV_DIST_SUFFIX ?= $(shell bash $(OPENVOCS_ROOT)/scripts/dist_suffix.sh)

OV_PACKAGE_RELEASE := $(or $(filter-out 0,$(OV_VERSION_BUILD_ID)),1)$(OV_DIST_SUFFIX)

endif # OV_MAKEFILE_DIST_INCLUDED
