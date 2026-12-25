# -*- Makefile -*-
#       ------------------------------------------------------------------------
#
#       Copyright 2025 German Aerospace Center DLR e.V. (GSOC)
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
#       Authors         Markus Töpfer
#
#       ------------------------------------------------------------------------
#
#       Install lib 
#
#    

-include makefiles/makefile_const.mk

OV_LIB_INSTALL_DIR      ?= $(OV_INSTALL_PREFIX)

OV_LIB_SOURCE_ROOT      := $(OPENVOCS_ROOT)/src/lib
OV_LIB_NAMES            := $(addprefix ov_, $(OV_LIBS_TO_PACKAGE))
OV_LIB_NAME_EDITION     := $(addsuffix $(OV_EDITION), $(OV_LIB_NAMES))

OV_LIB_FILES_0          := $(addsuffix $(OV_EDITION).so, $(OV_LIB_NAMES))
OV_LIB_FILES_1          := $(addsuffix $(OV_EDITION).so.$(OV_VERSION_MAJOR).$(OV_VERSION_MINOR), $(OV_LIB_NAMES))
OV_LIB_FILES_2          := $(addsuffix $(OV_EDITION).so.$(OV_VERSION_MAJOR).$(OV_VERSION_MINOR).$(OV_VERSION_PATCH), $(OV_LIB_NAMES))
OV_LIB_FILES_ABSPATH    := $(addprefix $(OV_LIBDIR)/lib, $(OV_LIB_FILES_0) $(OV_LIB_FILES_1) $(OV_LIB_FILES_2))

.PHONY: target_install_lib target_install_lib_header target_install_lib_sources target_install_lib_pkg_config

target_install_lib_header :
	$(OV_QUIET) sudo $(OV_MKDIR) $(OV_LIB_INSTALL_DIR)/include/openvocs
	$(OV_QUIET)for item in $(OV_LIB_NAMES) ; do \
		sudo $(OV_MKDIR) $(OV_LIB_INSTALL_DIR)/include/openvocs/$$item"$(OV_EDITION)"; \
		for hdr in $(OV_LIB_SOURCE_ROOT)/$$item/include/*.h; do \
			case "$$(basename "$$hdr")" in \
				testrun.h|*_test_interface.h|ov_test_*.h|ov_mc_test_common.h|ov_vocs_test_db.h) continue ;; \
			esac; \
			sudo $(OV_COPY) "$$hdr" $(OV_LIB_INSTALL_DIR)/include/openvocs/$$item"$(OV_EDITION)"/. ; \
		done; \
	done

target_install_lib_sources : $(OV_LIB_FILES_ABSPATH)
	$(OV_QUIET) echo "Creating $?"
	$(OV_QUIET) sudo $(OV_MKDIR) $(OV_LIB_INSTALL_DIR)/lib/openvocs
	$(OV_QUIET)for f in $?; do sudo cp -Pf $$f $(OV_LIB_INSTALL_DIR)/lib/openvocs; done

target_install_lib_pkg_config :
	$(OV_QUIET) sudo $(OV_MKDIR) $(OV_LIB_INSTALL_DIR)/lib/pkgconfig
	$(OV_QUIET)for item in $(OV_LIB_NAME_EDITION) ; do \
		pc="$(OV_LIB_INSTALL_DIR)/lib/pkgconfig/lib$$item.pc"; \
		printf '%s\n' \
			"prefix=$(OV_LIB_INSTALL_DIR)" \
			"exec_prefix=$(OV_LIB_INSTALL_DIR)" \
			"includedir=$(OV_LIB_INSTALL_DIR)/include" \
			"libdir=$(OV_LIB_INSTALL_DIR)/lib" \
			"" \
			"Name: lib$$item" \
			"Description: The $$item Library of openvocs" \
			"Version: $(OV_VERSION_MAJOR).$(OV_VERSION_MINOR).$(OV_VERSION_PATCH)" \
			"Cflags: -I$(OV_LIB_INSTALL_DIR)/include/openvocs/$$item" \
			"Libs: -L$(OV_LIB_INSTALL_DIR)/lib/openvocs/ -l$$item" \
			| sudo tee "$$pc" > /dev/null && \
		sudo chmod 0644 "$$pc"; \
	done

target_install_lib : target_install_lib_header target_install_lib_sources target_install_lib_pkg_config