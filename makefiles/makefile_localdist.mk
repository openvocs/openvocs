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
#       The files of the packages, see makefile_deb.mk and makefile_rpm.mk
#
#       ------------------------------------------------------------------------

-include makefiles/makefile_const.mk

LIB_FILES_0=$(addsuffix $(OV_EDITION).so, $(OV_LIBS_TO_PACKAGE))
LIB_FILES_1=$(addsuffix $(OV_EDITION).so.$(OV_VERSION_MAJOR).$(OV_VERSION_MINOR), $(OV_LIBS_TO_PACKAGE))
LIB_FILES_2=$(addsuffix $(OV_EDITION).so.$(OV_VERSION_MAJOR).$(OV_VERSION_MINOR).$(OV_VERSION_PATCH), $(OV_LIBS_TO_PACKAGE))
LIB_FILES_ABSPATH=$(addprefix $(OPENVOCS_ROOT)/build/lib/libov_, $(LIB_FILES_0) $(LIB_FILES_1) $(LIB_FILES_2))

BIN_FILES_ABSPATH=$(addprefix $(OPENVOCS_ROOT)/build/bin/ov_, $(OV_BINARIES_TO_PACKAGE))

# Put together anew each time: make compares the date of a directory, which does
# not tell that a file within was changed, and whatever was removed would stay.
#
# - The test certificates of resources/certificate are not packaged: their
#   private keys are public. ov_config.sh generates a key pair per host.
# - ov_cc_modules.sh is called by the packages with a module for the page of
#   ov_cc. The modules are part of these packages.
# - ov_config_service.sh is called by the package of each service: it creates
#   the configuration of the service if there is none.
# - The units of systemd are the ones of the packages, in /usr/lib/systemd/system:
#   /etc/systemd/system is the one of the admin (its units override them).
#   ov_relink_units.sh is called by the package of each service after an update:
#   up to 4.5.4 the units were in /etc/systemd/system, the links of an enabled
#   one point there.
# - The example DB of ov_cc (resources/config/auth) is not in /etc: ov_config.sh
#   copies it to /var/lib/openvocs/ov_cc/db/auth for an ov_cc without configuration
#   and DB. A file of the package there would come back with each update, after
#   ov_cc removed it from its DB.

.PHONY: localdist
localdist: build
	$(OV_QUIET)echo "Creating $(OV_LOCAL_DIST_DIR)"
	$(OV_QUIET)$(OV_RMDIR) $(OV_LOCAL_DIST_DIR)

	$(OV_QUIET)$(OV_MKDIR) $(OV_LOCAL_DIST_DIR)/usr/bin $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs
	$(OV_QUIET)$(OV_COPY) $(BIN_FILES_ABSPATH) $(OV_LOCAL_DIST_DIR)/usr/bin
	$(OV_QUIET)cp -P $(LIB_FILES_ABSPATH) $(OV_LOCAL_DIST_DIR)/usr/lib
	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/src/service/ov_cc/scripts/ov_cc_modules.sh $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs
	$(OV_QUIET)chmod 0755 $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs/ov_cc_modules.sh
	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/resources/debian/scripts/ov_config_service.sh $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs
	$(OV_QUIET)chmod 0755 $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs/ov_config_service.sh

	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/resources/debian/scripts/ov_relink_units.sh $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs
	$(OV_QUIET)chmod 0755 $(OV_LOCAL_DIST_DIR)/usr/lib/openvocs/ov_relink_units.sh

	$(OV_QUIET)$(OV_MKDIR) $(OV_LOCAL_DIST_DIR)/usr/lib/systemd/system
	$(OV_QUIET)install -m 0644 $(OPENVOCS_ROOT)/resources/systemd/global/* $(OV_LOCAL_DIST_DIR)/usr/lib/systemd/system

	$(OV_QUIET)$(OV_MKDIR) $(addprefix $(OV_LOCAL_DIST_DIR)/etc/openvocs/, \
		services certificate ov_cc_interconnect ov_cc/domains ov_cc_vocs/domains)
	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/resources/debian/scripts/ov_config.sh $(OV_LOCAL_DIST_DIR)/etc/openvocs

	$(OV_QUIET)$(OV_MKDIR) $(OV_LOCAL_DIST_DIR)/usr/share/openvocs/ov_cc
	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/resources/config/auth $(OV_LOCAL_DIST_DIR)/usr/share/openvocs/ov_cc

	$(OV_QUIET)$(OV_MKDIR) $(OV_LOCAL_DIST_DIR)/srv/openvocs/ov_cc
	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/src/HTML $(OV_LOCAL_DIST_DIR)/srv/openvocs
	$(OV_QUIET)$(OV_RMDIR) $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/.gitignore $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/.vscode
	# pages of the development: links into the source tree, and the pages of
	# single views or components with a dummy websocket (lib/test)
	$(OV_QUIET)grep -rl --include=index.html "/lib/test/" $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML | xargs rm -f
	$(OV_QUIET)$(OV_RMDIR) $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/dev.html $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/lib/test
	# the former admin console (no page links to it) and the demo pages of
	# single components: nothing of them is needed to serve the clients
	$(OV_QUIET)$(OV_RMDIR) $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/admin
	$(OV_QUIET)find $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML -path '*/components/*' -name index.html -type f -exec rm -f {} +
	# what is for the development only: the style guide (inline scripts and
	# styles, images of other sites), the former app page (it names scripts
	# which are not there), the demo data of lib/test and notes
	$(OV_QUIET)$(OV_RMDIR) $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/documentation \
		$(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/app/index.html \
		$(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/lib/data \
		$(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML/readme.md
	$(OV_QUIET)find $(OV_LOCAL_DIST_DIR)/srv/openvocs/HTML -name 'manual_tests*.md' -type f -exec rm -f {} +
	$(OV_QUIET)$(OV_COPY) $(OPENVOCS_ROOT)/src/service/ov_cc/HTML/* $(OV_LOCAL_DIST_DIR)/srv/openvocs/ov_cc
	$(OV_QUIET)$(OV_RMDIR) $(OV_LOCAL_DIST_DIR)/srv/openvocs/ov_cc/modules
	$(OV_QUIET)find $(OV_LOCAL_DIST_DIR) -name .DS_Store -type f -exec rm -f {} +
	# the modes of the packages, not the ones of the umask of who builds them
	# (cp keeps those): readable by all, written by root only
	$(OV_QUIET)chmod -R u+rwX,go+rX,go-w $(OV_LOCAL_DIST_DIR)
	$(OV_QUIET)chmod 0755 $(OV_LOCAL_DIST_DIR)/etc/openvocs/ov_config.sh
