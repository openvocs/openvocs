# -*- Makefile -*-
#       ------------------------------------------------------------------------
#
#       Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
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
#       Shared constants, paths, compiler/linker hardening flags, and RPATH
#       setup for external openvocs modules.
#
#       Required before including:
#         OV_MOD_PREFIX        (e.g. OV_PRO, OV_SIPGW, OV_PBX, ...)
#         OV_MOD_ROOT          (e.g. $(OV_PRO_ROOT))
#
#       Optional before including:
#         OV_MOD_EXTRA_INC     (extra include flags, e.g. -isystem $(OV_SIPGW_ROOT)/build/include)
#         OV_MOD_EXTERN_LIBS   (Darwin pkg-config libs; default: openssl libsrtp2 opus)
#         OV_MOD_COMMUNITY_REL (relative path from module root to community; default: community)
#         OV_MOD_TEST_CERTS    (set to 1 to define *_TEST_CERT_{ONE,TWO}{,_KEY})
#         OV_MOD_RELEASE_NAME  (optional release archive basename)

# Active prefix consumed by makefile_module_targets.mk and makefile_module_html.mk
OV_MOD_ACTIVE_PREFIX := $(OV_MOD_PREFIX)

# Community version/edition (OV_EDITION, OV_VERSION_*) and module version
ifneq (,$(wildcard $(OPENVOCS_ROOT)/makefiles/makefile_version.mk))
include $(OPENVOCS_ROOT)/makefiles/makefile_version.mk
endif
ifneq (,$(wildcard $(OV_MOD_ROOT)/makefiles/makefile_version.mk))
include $(OV_MOD_ROOT)/makefiles/makefile_version.mk
endif

# Generic source discovery (filter out both *_test.c and *_test_interface.c)
G_HEADERS           := $(wildcard include/*.h)
G_SOURCES_C         := $(wildcard src/*.c)
G_TEST_SOURCES      := $(wildcard src/*_test.c)
G_TEST_IF_SRC       := $(wildcard src/*_test_interface.c)
G_SOURCES           := $(filter-out $(G_TEST_SOURCES) $(G_TEST_IF_SRC), $(G_SOURCES_C))

_OV_MOD_UNAME       := $(shell uname)
_OV_MOD_MACHINE     := $(shell uname -m)
_OV_MOD_COMM_REL    := $(or $(strip $(OV_MOD_COMMUNITY_REL)),community)
_OV_MOD_BUILD_MODE  := $(or $(strip $($(OV_MOD_PREFIX)_BUILD_MODE)),$(strip $(OV_BUILD_MODE)))

# Pull shared compiler/hardening/sanitizer/coverage flags from community
OV_FLAGS_UNAME       := $(_OV_MOD_UNAME)
OV_FLAGS_MACHINE     := $(_OV_MOD_MACHINE)
OV_FLAGS_BUILD_MODE  := $(_OV_MOD_BUILD_MODE)
OV_FLAGS_PREFIX_ROOT := $(OV_MOD_ROOT)
OV_FLAGS_EXTERN_LIBS := $(or $(strip $(OV_MOD_EXTERN_LIBS)),openssl libsrtp2 opus)
include $(OPENVOCS_ROOT)/makefiles/makefile_flags.mk

define _OV_DEFINE_MODULE_CONST
$(1)_HDR                := $$(if $$(L_HEADERS),$$(L_HEADERS),$$(G_HEADERS))
$(1)_SRC                := $$(if $$(L_SOURCES),$$(L_SOURCES),$$(G_SOURCES))
$(1)_TEST_SOURCES       := $$(if $$(L_TEST_SOURCES),$$(L_TEST_SOURCES),$$(G_TEST_SOURCES))
$(1)_TEST_IF_SRC        := $$(if $$(L_TEST_IF_SRC),$$(L_TEST_IF_SRC),$$(G_TEST_IF_SRC))

$(1)_MKDIR              := mkdir -p
$(1)_RM                 := rm -f
$(1)_RMDIR              := rm -rf
$(1)_SYMLINK            := ln -sf
$(1)_COPY               := cp -r

$(1)_NUL                := /dev/null
$(1)_NUL_STDERR         := 2>$$($(1)_NUL) || true
$(1)_NUL_STDOUT         := 1>$$($(1)_NUL) || true
$(1)_DEV_NULL           := $$($(1)_NUL_STDOUT) $$($(1)_NUL_STDERR)

$(1)_QUIET              ?= @
$(1)_QUIET_MAKE         ?= --no-print-directory

$(1)_SOURCEDIR          := $(OV_MOD_ROOT)/src
$(1)_BUILDDIR           := $$(abspath $(OV_MOD_ROOT)/build)
$(1)_OBJDIR             := $$($(1)_BUILDDIR)/obj
$(1)_LIBDIR             := $$($(1)_BUILDDIR)/lib
$(1)_BINDIR             := $$($(1)_BUILDDIR)/bin
$(1)_PLUGINDIR          := $$($(1)_BUILDDIR)/plugins
$(1)_TESTDIR            := $$($(1)_BUILDDIR)/test
$(1)_INSTALLDIR         := /usr/local/bin
$(1)_TEMPDIR            := /tmp
$(1)_INSTALL_PREFIX     := /usr/local
$(1)_LOCAL_DIST_DIR     := $$($(1)_BUILDDIR)/localdist

$(1)_INC                := -Iinclude -I$$($(1)_BUILDDIR) -I$$($(1)_BUILDDIR)/include $(OV_MOD_EXTRA_INC) -isystem $(OPENVOCS_ROOT)/build/include

$(1)_DIRNAME            := $$(notdir $$(CURDIR))
$(1)_LIBNAME            := lib$$($(1)_DIRNAME)

$(1)_UNAME              := $(_OV_MOD_UNAME)
$(1)_MACHINE            := $(_OV_MOD_MACHINE)
$(1)_STRIP              ?= strip --strip-unneeded

$(1)_TARGET             = $$($(1)_STATIC) $$($(1)_SHARED)
$(1)_TEST_TARGET        = $$(addprefix $$($(1)_TESTDIR)/$$($(1)_DIRNAME)/,$$(patsubst %.c,%.run,$$(notdir $$($(1)_TEST_SOURCES))))
$(1)_TEST_RESOURCE_DIR  := $$($(1)_BUILDDIR)/test/$$($(1)_DIRNAME)/resources/

# OV_VERSION... macros are required by community headers (ov_version.h)
BUILD_DEFINITIONS = -D $(1)_ROOT='"$(OV_MOD_ROOT)"' \
                    -D $(1)_VERSION='"$$($(1)_VERSION)"' \
                    -D $(1)_VERSION_BUILD_ID='"$$($(1)_VERSION_BUILD_ID)"' \
                    -D $(1)_VERSION_COMMIT_ID='"$$($(1)_VERSION_COMMIT_ID)"' \
                    -D $(1)_VERSION_BUILD_DATE='"$$($(1)_VERSION_BUILD_DATE)"' \
                    -D $(1)_VERSION_COMPILER='"$$($(1)_VERSION_COMPILER)"' \
                    -D OV_VERSION='"$$($(1)_VERSION)"' \
                    -D OV_VERSION_BUILD_ID='"$$($(1)_VERSION_BUILD_ID)"' \
                    -D OV_VERSION_COMMIT_ID='"$$($(1)_VERSION_COMMIT_ID)"' \
                    -D OV_VERSION_BUILD_DATE='"$$($(1)_VERSION_BUILD_DATE)"' \
                    -D OV_VERSION_COMPILER='"$$($(1)_VERSION_COMPILER)"'

TEST_DEFINITIONS  = -D $(1)_TEST_RESOURCE_DIR='"$$($(1)_TEST_RESOURCE_DIR)"'

ifeq ($(OV_MOD_TEST_CERTS),1)
$(1)_TEST_CERT_ONE      := $(OV_MOD_ROOT)/resources/certificate/one.crt
$(1)_TEST_CERT_ONE_KEY  := $(OV_MOD_ROOT)/resources/certificate/one.key
$(1)_TEST_CERT_TWO      := $(OV_MOD_ROOT)/resources/certificate/two.crt
$(1)_TEST_CERT_TWO_KEY  := $(OV_MOD_ROOT)/resources/certificate/two.key
TEST_DEFINITIONS       += -D $(1)_TEST_CERT_ONE='"$$($(1)_TEST_CERT_ONE)"' \
                          -D $(1)_TEST_CERT_ONE_KEY='"$$($(1)_TEST_CERT_ONE_KEY)"' \
                          -D $(1)_TEST_CERT_TWO='"$$($(1)_TEST_CERT_TWO)"' \
                          -D $(1)_TEST_CERT_TWO_KEY='"$$($(1)_TEST_CERT_TWO_KEY)"'
endif

ifneq (,$(strip $(OV_MOD_RELEASE_NAME)))
$(1)_RELEASE_NAME           := $(strip $(OV_MOD_RELEASE_NAME))
$(1)_TEMP_RELEASE_DIR       := $$($(1)_TEMPDIR)/$$($(1)_RELEASE_NAME)
$(1)_RELEASE_ARCHIVE        := $$($(1)_BUILDDIR)/$$($(1)_RELEASE_NAME).tar.gz
$(1)_TEMP_RELEASE_RESOURCES := $$(addprefix $$($(1)_TEMP_RELEASE_DIR)/,$$($(1)_RELEASE_RESOURCES))
$(1)_RELEASE_CONFIG_DIR     := $$($(1)_TEMP_RELEASE_DIR)/config
endif

$(1)_EXTERN_LIBS        := $(OV_FLAGS_EXTERN_LIBS)
$(1)_EXTERN_LPATH       := $(OV_COMMON_EXTERN_LPATH)

CFLAGS                  += $(OV_COMMON_CFLAGS) $$(OV_COMMON_CFLAGS_MJ) $$($(1)_INC)
LFLAGS                   = $(OV_COMMON_LFLAGS) -L$$($(1)_LIBDIR) -L$(OPENVOCS_ROOT)/build/lib
$(1)_EXEC_LFLAGS        += $(OV_COMMON_EXEC_LFLAGS)

# Build-tree DT_RPATH on Linux (omitted for package builds when OV_NO_RPATH,
# $(1)_NO_RPATH, or $(1)_PACKAGE is truthy).
ifeq ($$($(1)_UNAME), Linux)
_OV_MOD_NO_RPATH := $$(strip $$(filter-out 0 false no,$$($(1)_PACKAGE))$$(filter-out 0 false no,$$($(1)_NO_RPATH))$$(filter-out 0 false no,$$(OV_NO_RPATH)))
ifeq (,$$(_OV_MOD_NO_RPATH))
$(1)_RPATH_BIN          = -Wl,--disable-new-dtags \
                          -Wl,-rpath,'$$$$ORIGIN/../lib:$$$$ORIGIN/../../$(_OV_MOD_COMM_REL)/build/lib'
$(1)_RPATH_LIB          = -Wl,--disable-new-dtags \
                          -Wl,-rpath,'$$$$ORIGIN:$$$$ORIGIN/../../$(_OV_MOD_COMM_REL)/build/lib'
else
$(1)_RPATH_BIN          =
$(1)_RPATH_LIB          =
endif
$(1)_RPATH_TEST         = -Wl,--disable-new-dtags \
                          -Wl,-rpath,'$$$$ORIGIN/../../lib:$$$$ORIGIN/../../../$(_OV_MOD_COMM_REL)/build/lib'
endif
endef

$(eval $(call _OV_DEFINE_MODULE_CONST,$(OV_MOD_PREFIX)))
