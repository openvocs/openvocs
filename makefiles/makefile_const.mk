# -*- Makefile -*-
#       ------------------------------------------------------------------------
#
#       Copyright 2020 German Aerospace Center DLR e.V. (GSOC)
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
#       Authors         Udo Haering, Michael J. Beer, Markus Töpfer
#       Date            2020-01-21
#
#       ------------------------------------------------------------------------

ifndef OV_MAKEFILE_CONST_INCLUDED
OV_MAKEFILE_CONST_INCLUDED := 1

include $(OPENVOCS_ROOT)/makefiles/makefile_version.mk

# generic source files
G_HEADERS            := $(wildcard include/*.h)
G_SOURCES_C        := $(wildcard src/*.c)
G_TEST_SOURCES     := $(wildcard src/*_test.c)
G_TEST_IF_SRC    := $(wildcard src/*_test_interface.c)
G_SOURCES        := $(filter-out $(G_TEST_SOURCES) $(G_TEST_IF_SRC), $(G_SOURCES_C))

# const variables to use (generic may be overriden using L_* )
OV_HDR            := $(if $(L_HEADERS),$(L_HEADERS),$(G_HEADERS))
OV_SRC            := $(if $(L_SOURCES),$(L_SOURCES),$(G_SOURCES))
OV_TEST_SOURCES    := $(if $(L_TEST_SOURCES),$(L_TEST_SOURCES),$(G_TEST_SOURCES))
OV_TEST_IF_SRC    := $(if $(L_TEST_IF_SRC),$(L_TEST_IF_SRC),$(G_TEST_IF_SRC))

# shell commands
OV_MKDIR           := mkdir -p
OV_RM              := rm -f
OV_RMDIR           := rm -rf
OV_SYMLINK         := ln -sf
OV_COPY            := cp -r

# redirection (suppressing printouts from command line tools))
OV_NUL             := /dev/null
OV_NUL_STDERR      := 2>$(OV_NUL) || true
OV_NUL_STDOUT      := 1>$(OV_NUL) || true
OV_DEV_NULL        := $(OV_NUL_STDOUT) $(OV_NUL_STDERR)

# make commands quiet
OV_QUIET           ?= @
#OV_QUIET            =

# prevent make from displaying 'Entering/Leaving directory ...'
OV_QUIET_MAKE      ?= --no-print-directory

# directories
OV_SOURCEDIR       := $(OPENVOCS_ROOT)/src
OV_BUILDDIR        := $(OPENVOCS_ROOT)/build
OV_BUILDDIR        := $(abspath $(OV_BUILDDIR))
OV_OBJDIR          := $(OV_BUILDDIR)/obj
OV_LIBDIR          := $(OV_BUILDDIR)/lib
OV_BINDIR          := $(OV_BUILDDIR)/bin
OV_TESTDIR         := $(OV_BUILDDIR)/test
OV_PLUGINDIR       := $(OV_BUILDDIR)/plugins
OV_INSTALLDIR      := /usr/local/bin
OV_PLUGINS_INSTALLDIR   := /usr/lib/openvocs/plugins

OV_TEMPDIR         := /tmp

OV_INSTALL_PREFIX  := /usr/local

# The tests use copies which belong to who runs them, made by the test program
# as it starts (test/certificate/ov_test_certificate.c)
OV_TEST_CERT_SOURCE_DIR := $(OPENVOCS_ROOT)/resources/certificate
OV_TEST_CERT_DIR   := $(OV_TESTDIR)/certificate
OV_TEST_CERT        := $(OV_TEST_CERT_DIR)/openvocs.test.crt
OV_TEST_CERT_KEY   := $(OV_TEST_CERT_DIR)/openvocs.test.key
OV_TEST_CERT_ONE       := $(OV_TEST_CERT_DIR)/one.crt
OV_TEST_CERT_ONE_KEY   := $(OV_TEST_CERT_DIR)/one.key
OV_TEST_CERT_TWO       := $(OV_TEST_CERT_DIR)/two.crt
OV_TEST_CERT_TWO_KEY   := $(OV_TEST_CERT_DIR)/two.key


# # dependencies
# # ==> to be changed !!
# OV_DEPENDFILE      := .depend

# include paths
OV_INC             := -Iinclude -I$(OV_BUILDDIR) -I$(OV_BUILDDIR)/include

OV_DIRNAME         := $(notdir $(CURDIR))
OV_LIBNAME         := lib$(OV_DIRNAME)

OV_UNAME             := $(shell uname)
OV_MACHINE           := $(shell uname -m)

#.............................................................................
# distinguish libs and executables
#
# IMPORTANT:
# this _MUST_ be defined as a recursively expanded variable!!
OV_TARGET           = $(OV_STATIC) $(OV_SHARED)
OV_TEST_TARGET      = $(addprefix $(OV_TESTDIR)/$(OV_DIRNAME)/,$(patsubst %.c,%.run, $(notdir $(OV_TEST_SOURCES))))
#.............................................................................
# test sources directory
OV_TEST_RESOURCE_DIR := $(OV_BUILDDIR)/test/$(OV_DIRNAME)/resources/

#.............................................................................

BUILD_DEFINITIONS = -D OPENVOCS_ROOT='"$(OPENVOCS_ROOT)"' \
                    -D OV_VERSION='"$(OV_VERSION)"' \
                    -D OV_VERSION_BUILD_ID='"$(OV_VERSION_BUILD_ID)"' \
                    -D OV_VERSION_COMMIT_ID='"$(OV_VERSION_COMMIT_ID)"' \
                    -D OV_VERSION_BUILD_DATE='"$(OV_VERSION_BUILD_DATE)"' \
                    -D OV_VERSION_COMPILER='"$(OV_VERSION_COMPILER)"' \
                    -D OV_PLUGINS_INSTALLDIR='"$(OV_PLUGINS_INSTALLDIR)"' \

# Directory of the password files ov_cc may name for the interconnect, and of
# password_media, the default of control/service/login/path of mixer, ice_proxy,
# vad and merge (default /etc/openvocs/services/). For local development make
# OV_SERVICE_PASSWORD_DIR=<directory>/ with a copy of
# src/service/config/proxy_password named password_media there.
ifdef OV_SERVICE_PASSWORD_DIR
BUILD_DEFINITIONS += \
    -D OV_MIXER_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"' \
    -D OV_VAD_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"' \
    -D OV_MERGE_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"' \
    -D OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"' \
    -D OV_INTERCONNECT_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"'
endif

# Directory of the config files the services load without -c: config.yaml,
# ov_cc/config.json. Builds of the packages (OV_BUILD_MODE=STRIP, see
# scripts/ci_package.sh) use the one of the packages; other builds the example
# configs of the source tree (src/service/config). Set by hand e.g. with
# make OV_SERVICE_CONFIG_DIR=/etc/openvocs
ifeq ($(OV_BUILD_MODE), STRIP)
OV_SERVICE_CONFIG_DIR ?= /etc/openvocs
endif
ifdef OV_SERVICE_CONFIG_DIR
BUILD_DEFINITIONS += -D OV_SERVICE_CONFIG_DIR='"$(OV_SERVICE_CONFIG_DIR)"'
endif

#.............................................................................

TEST_DEFINITIONS =  -D OV_TEST_RESOURCE_DIR='"$(OV_TEST_RESOURCE_DIR)"' \
                    -D OV_TEST_CERT_DIR='"$(OV_TEST_CERT_DIR)"' \
                    -D OV_TEST_CERT='"$(OV_TEST_CERT)"' \
                    -D OV_TEST_CERT_KEY='"$(OV_TEST_CERT_KEY)"' \
                    -D OV_TEST_CERT_ONE='"$(OV_TEST_CERT_ONE)"' \
                    -D OV_TEST_CERT_ONE_KEY='"$(OV_TEST_CERT_ONE_KEY)"' \
                    -D OV_TEST_CERT_TWO='"$(OV_TEST_CERT_TWO)"' \
                    -D OV_TEST_CERT_TWO_KEY='"$(OV_TEST_CERT_TWO_KEY)"' \

#.............................................................................

OV_RELEASE_SCRIPTS :=
# resources/certificate holds test keys only, which are public: not released
OV_RELEASE_DATA :=

OV_RELEASE_RESOURCES_CORE  :=    lib bin env.sh $(OV_RELEASE_SCRIPTS) \
                                $(OV_RELEASE_DATA) \
                                resources/config src/HTML

OV_RELEASE_RESOURCES  :=     $(OV_RELEASE_RESOURCES_CORE) \
                            resources/systemd

OV_RELEASE_NAME       := openvocs
OV_TEMP_RELEASE_DIR   := $(OV_TEMPDIR)/$(OV_RELEASE_NAME)
OV_RELEASE_ARCHIVE    := $(OV_BUILDDIR)/$(OV_RELEASE_NAME).tar.gz
OV_TEMP_RELEASE_RESOURCES  := $(addprefix $(OV_TEMP_RELEASE_DIR)/,$(OV_RELEASE_RESOURCES))
OV_RELEASE_CONFIG_DIR := $(OV_TEMP_RELEASE_DIR)/config

#.............................................................................

# Build distribution organised the default linux root tree manner:
# - configs goes to etc/
# - binaries go to usr/lib/
#   ...
# Used for package managers to build their packages.
OV_LOCAL_DIST_DIR=$(OV_BUILDDIR)/localdist
OV_SIP_LOCAL_DIST_DIR=$(OV_BUILDDIR)/localdist_sip
OV_PLUGINS_LOCAL_DIST_DIR=$(OV_BUILDDIR)/localdist_plugins

OV_LIBS_TO_PACKAGE = arch log base value xml net sdp rtp pcm16s mp3 amr_wb \
    encryption codec os pcm_gen format http sip io media \
    auth loop worm ice ice_proxy ldap vocs_db interconnect vad merge webauthn \
    license app core vocs mixer
ifeq ($(OV_UNAME), Linux)
    OV_LIBS_TO_PACKAGE += os_linux
endif
ifeq ($(OV_UNAME), Darwin)
    OV_LIBS_TO_PACKAGE += os_macOS
endif

OV_BINARIES_TO_PACKAGE = stun_server stun_client \
    cc cc_vocs cc_ice_proxy cc_mixer cc_vad cc_merge cc_interconnect \
    mc_socket_debug test_mc mc_cli \
    domain_config_verify \
    ldap_user_import ldap_role_import \
    password interconnect_command cc_log
ifeq ($(OV_UNAME), Linux)
    OV_BINARIES_TO_PACKAGE += rtp_cli
endif

OV_SIP_BINARIES_TO_PACKAGE=sip_gateway

#.............................................................................

# Shared compiler, warning, hardening, sanitizer, and coverage flags
OV_FLAGS_UNAME       := $(OV_UNAME)
OV_FLAGS_MACHINE     := $(OV_MACHINE)
OV_FLAGS_BUILD_MODE  := $(OV_BUILD_MODE)
OV_FLAGS_PREFIX_ROOT := $(OPENVOCS_ROOT)
OV_FLAGS_EXTERN_LIBS := openssl libsrtp2 opus
include $(OPENVOCS_ROOT)/makefiles/makefile_flags.mk

OV_EXTERN_LIBS      := $(OV_FLAGS_EXTERN_LIBS)
OV_EXTERN_LPATH     := $(OV_COMMON_EXTERN_LPATH)

# macOS comes with LDAP (marked as deprecated), without a file for pkg-config
ifeq ($(OV_UNAME), Darwin)
    OV_LDAP_CFLAGS  = -Wno-deprecated-declarations
    OV_LDAP_LIBS    = -lldap -llber
else
    OV_LDAP_CFLAGS  = `pkg-config --cflags ldap 2>/dev/null`
    # (OpenLDAP before 2.5 has no file for pkg-config)
    OV_LDAP_LIBS    = `pkg-config --libs ldap 2>/dev/null || echo -lldap -llber`
endif

CFLAGS             += $(OV_COMMON_CFLAGS) $(OV_COMMON_CFLAGS_MJ) $(OV_INC)
OV_STRIP            ?= $(OV_COMMON_STRIP)
LFLAGS              = $(OV_COMMON_LFLAGS)
OV_EXEC_LFLAGS     += $(OV_COMMON_EXEC_LFLAGS)

#.............................................................................

OV_PLUGINS_DIR      = src/plugins
OV_PLUGINS_PRESENT  = $(shell if [ -d $(OV_PLUGINS_DIR) ]; then echo 1; else echo 0; fi)

#.............................................................................

OV_JAVASCRIPT_VERSION_FILE=$(OPENVOCS_ROOT)/src/HTML/VERSION.js

# PYTHON configuration

OV_PYTHON_LINTER_LOG_FILE=$(OV_BUILDDIR)/python_format_errors.txt

endif # OV_MAKEFILE_CONST_INCLUDED
