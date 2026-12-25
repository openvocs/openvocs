# -*- Makefile -*-
#       ------------------------------------------------------------------------
#
#       Copyright 2023 German Aerospace Center DLR e.V. (GSOC)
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
#       Authors         Michael J. Beer
#
#       ------------------------------------------------------------------------
#
#       Create deb archives for ubuntu/debian: openvocs-common, one package
#       per service (openvocs-cc ...), the meta package openvocs, and the
#       transitional openvocs-services and openvocs-config, see resources/debian
#
#       ------------------------------------------------------------------------

-include makefiles/makefile_const.mk
-include makefiles/makefile_dist.mk

ifeq (, $(shell which dpkg))

.PHONY: deb
deb:
	$(OV_QUIET)echo "Your platform does not allow building debs ('dpkg' not found)"

else

OV_DEB_ARCH=$(shell dpkg --print-architecture)

DEB_BUILD_DIR=$(OV_BUILDDIR)/deb
OV_DEB_SHLIBDEPS=$(DEB_BUILD_DIR)/shlibdeps

.PHONY: deb
deb: $(OV_DEB_SHLIBDEPS)
	$(OV_QUIET)echo "Building the packages $(OV_VERSION)-$(OV_PACKAGE_RELEASE)"
	$(OV_QUIET)bash $(OPENVOCS_ROOT)/scripts/copyright.sh > $(DEB_BUILD_DIR)/copyright
	$(OV_QUIET)OV_DEB_LIBRARIES="$$(cat $(OV_DEB_SHLIBDEPS)/depends)" \
	    OV_DEB_COPYRIGHT=$(DEB_BUILD_DIR)/copyright \
	    bash $(OPENVOCS_ROOT)/scripts/package_deb.sh $(OV_LOCAL_DIST_DIR) \
	    $(OPENVOCS_ROOT)/resources/debian $(DEB_BUILD_DIR)/packages $(OV_BUILDDIR) \
	    bash $(OPENVOCS_ROOT)/scripts/fill_placeholders.sh \
	    $(OV_VERSION) $(OV_DEB_ARCH) "$(OV_PACKAGE_RELEASE)"

.PHONY: sign-deb apt-repo
sign-deb:
	$(OV_QUIET)bash $(OPENVOCS_ROOT)/scripts/sign_packages.sh sign \
	    --export-key $(OV_BUILDDIR) $(OV_BUILDDIR)/*.deb

apt-repo:
	$(OV_QUIET)bash $(OPENVOCS_ROOT)/scripts/build_repo.sh apt \
	    --in $(OV_BUILDDIR) --out $(OV_BUILDDIR)/repo/apt \
	    --codename $(or $(OV_APT_CODENAME),stable) \
	    --suite $(or $(OV_APT_SUITE),stable) $(if $(OV_REPO_URL),--url $(OV_REPO_URL))

# The libraries needed, with the names and the least versions of the distribution
# the package is built on. (The ones of openvocs are part of the package, there
# is no information about them.)
.PHONY: $(OV_DEB_SHLIBDEPS)
$(OV_DEB_SHLIBDEPS): localdist
	$(OV_QUIET)$(OV_MKDIR) $(OV_DEB_SHLIBDEPS)/debian
	$(OV_QUIET)printf 'Source: openvocs\n\nPackage: openvocs\nArchitecture: any\n' > $(OV_DEB_SHLIBDEPS)/debian/control
	$(OV_QUIET)cd $(OV_DEB_SHLIBDEPS) && dpkg-shlibdeps -O --ignore-missing-info \
	    -l$(OV_LOCAL_DIST_DIR)/usr/lib \
	    $(OV_LOCAL_DIST_DIR)/usr/bin/ov_* $(OV_LOCAL_DIST_DIR)/usr/lib/libov_*.so \
	    > shlibs 2> warnings || { cat warnings; exit 1; }
	$(OV_QUIET)sed -n 's/^shlibs:Depends=//p' $(OV_DEB_SHLIBDEPS)/shlibs > $(OV_DEB_SHLIBDEPS)/depends
	$(OV_QUIET)test -s $(OV_DEB_SHLIBDEPS)/depends

endif
