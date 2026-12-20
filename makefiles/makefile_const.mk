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

OV_TEST_CERT        := $(OPENVOCS_ROOT)/resources/certificate/openvocs.test.crt
OV_TEST_CERT_KEY   := $(OPENVOCS_ROOT)/resources/certificate/openvocs.test.key
OV_TEST_CERT_ONE       := $(OPENVOCS_ROOT)/resources/certificate/one.crt
OV_TEST_CERT_ONE_KEY   := $(OPENVOCS_ROOT)/resources/certificate/one.key
OV_TEST_CERT_TWO       := $(OPENVOCS_ROOT)/resources/certificate/two.crt
OV_TEST_CERT_TWO_KEY   := $(OPENVOCS_ROOT)/resources/certificate/two.key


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

# Directory of the password files ov_cc may name for the login of mixer,
# ice_proxy, vad and interconnect at their manager (default
# /etc/openvocs/services/). For local development with the example config of
# src/service/config: make OV_SERVICE_PASSWORD_DIR=$OPENVOCS_ROOT/src/service/config/
ifdef OV_SERVICE_PASSWORD_DIR
BUILD_DEFINITIONS += \
    -D OV_MIXER_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"' \
    -D OV_VAD_DAEMON_PASSWORD_DIR='"$(OV_SERVICE_PASSWORD_DIR)"' \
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
# Reproducible packages: the directory the sources were built in is not in
# the binaries (__FILE__, debug information), see OV_SOURCE_DATE_EPOCH too
CFLAGS                += -ffile-prefix-map=$(OPENVOCS_ROOT)/=
endif
ifdef OV_SERVICE_CONFIG_DIR
BUILD_DEFINITIONS += -D OV_SERVICE_CONFIG_DIR='"$(OV_SERVICE_CONFIG_DIR)"'
endif

#.............................................................................

TEST_DEFINITIONS =  -D OV_TEST_RESOURCE_DIR='"$(OV_TEST_RESOURCE_DIR)"' \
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
    auth loop worm ice ice_proxy ldap vocs_db interconnect vad webauthn \
    license app core vocs mixer
ifeq ($(OV_UNAME), Linux)
    OV_LIBS_TO_PACKAGE += os_linux
endif
ifeq ($(OV_UNAME), Darwin)
    OV_LIBS_TO_PACKAGE += os_macOS
endif

OV_BINARIES_TO_PACKAGE = stun_server stun_client \
    cc cc_vocs cc_ice_proxy cc_mixer cc_vad cc_interconnect \
    mc_socket_debug test_mc mc_cli \
    domain_config_verify \
    ldap_user_import ldap_role_import \
    password interconnect_command cc_log
ifeq ($(OV_UNAME), Linux)
    OV_BINARIES_TO_PACKAGE += rtp_cli
endif

OV_SIP_BINARIES_TO_PACKAGE=sip_gateway

#.............................................................................

# CLANG specifics
CFLAGS             += -fstrict-aliasing -Wno-trigraphs

#.............................................................................
#
# these _must_ not be prefixed ...
# -Wno-missing-braces is disabled with GCC by default, but clang still uses it
#

CFLAGS             += -Wall -Wextra -Wformat=2 -Wformat-security -Wnull-dereference -Wstrict-prototypes -fPIC $(OV_INC)

# Warnings are errors of the development and of CI. Builds of the packages
# (OV_BUILD_MODE=STRIP) keep the ones which are a danger only: a new warning of
# the compiler of a distribution does not stop its package. OV_WERROR=1 or 0
# chooses either.
ifeq ($(OV_BUILD_MODE), STRIP)
    OV_WERROR ?= 0
else
    OV_WERROR ?= 1
endif

ifeq ($(OV_WERROR), 1)
    CFLAGS         += -Werror
else
    CFLAGS         += -Werror=format-security -Werror=implicit-function-declaration -Werror=return-type
endif
CFLAGS             += -std=c11 -D _DEFAULT_SOURCE -D _POSIX_C_SOURCE=200809
CFLAGS             += -D _XOPEN_SOURCE=500
# To make clang accept C11 '{0}' initialisation ...
CFLAGS             +=  -Wno-missing-braces

ifeq ($(OV_UNAME), Darwin)
    CFLAGS         +=  -D _DARWIN_C_SOURCE=__DARWIN_C_FULL
endif

# On macOS the libraries are not within the default search paths (e.g.
# /opt/homebrew): headers of other modules include them as well, so the paths
# are required everywhere.
ifeq ($(OV_UNAME), Darwin)
    OV_EXTERN_LIBS   := openssl libsrtp2 opus
    CFLAGS         += $(shell pkg-config --cflags $(OV_EXTERN_LIBS) 2>/dev/null)
    OV_EXTERN_LPATH := $(shell pkg-config --libs-only-L $(OV_EXTERN_LIBS) 2>/dev/null)
endif

# macOS comes with LDAP (marked as deprecated), without a file for pkg-config
ifeq ($(OV_UNAME), Darwin)
    OV_LDAP_CFLAGS  = -Wno-deprecated-declarations
    OV_LDAP_LIBS    = -lldap -llber
else
    OV_LDAP_CFLAGS  = `pkg-config --cflags ldap 2>/dev/null`
    # (OpenLDAP before 2.5 has no file for pkg-config, e.g. the one of Leap 15)
    OV_LDAP_LIBS    = `pkg-config --libs ldap 2>/dev/null || echo -lldap -llber`
endif

# when clang is used write some compile_command.json per file
ifeq ($(CC), clang)
    CFLAGS         +=  -MJ $@.json
endif

# Debug / Release / Sanitizer optimization & hardening flags:
#   default:        Release (-O2 -g -D_FORTIFY_SOURCE=3 -fstack-protector-strong ...)
#   DEBUG=1:        Debug   (-O0 -DDEBUG -g)
#   OV_SANITIZE=..: Sanitizer (-O1 -g -fsanitize=...)
#   OV_COVERAGE=1:  Coverage  (-O0 -g --coverage, see scripts/ci.sh coverage)

ifdef DEBUG

CFLAGS             += -O0 -DDEBUG -g

else ifdef OV_COVERAGE

CFLAGS             += -O0 -g

else ifdef OV_SANITIZE

CFLAGS             += -O1 -g

else

# -U first: some distributions predefine _FORTIFY_SOURCE, a redefinition would
# be a warning, which -Werror turns into an error. glibc before 2.34 treats
# level 3 as level 2.
CFLAGS             += -O2 -g -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 \
                      -fstack-protector-strong -fno-strict-overflow \
                      -fno-delete-null-pointer-checks \
                      -ftrivial-auto-var-init=zero

# Not supported by Apple clang, nor by gcc for 32 bit ARM (Raspbian)
ifeq ($(OV_UNAME), Linux)
ifneq ($(filter x86_64 aarch64,$(OV_MACHINE)),)
CFLAGS             += -fstack-clash-protection
endif
ifeq ($(OV_MACHINE), x86_64)
CFLAGS             += -fcf-protection=full
endif
ifeq ($(OV_MACHINE), aarch64)
CFLAGS             += -mbranch-protection=standard
endif
endif

endif

OV_STRIP            ?= strip
LFLAGS              = $(OV_EXTERN_LPATH)

ifdef DEBUG
LFLAGS             += -rdynamic
endif

ifeq ($(OV_UNAME), Linux)
ifndef DEBUG
ifndef OV_COVERAGE
ifndef OV_SANITIZE
LFLAGS             += -Wl,-z,relro,-z,now,-z,noexecstack
OV_EXEC_LFLAGS     += -pie
endif
endif
endif
endif

# Sanitizer builds - switch on on command line like
# OV_SANITIZE=address,undefined make -j 4
# OV_SANITIZE=thread make -j 4
# (see scripts/ci.sh; do not mix objects of builds with different values)

ifdef OV_SANITIZE

CFLAGS             += -fsanitize=$(OV_SANITIZE) -fno-omit-frame-pointer
ifneq (,$(findstring undefined,$(OV_SANITIZE)))
CFLAGS             += -fno-sanitize-recover=undefined
endif
LFLAGS             += -fsanitize=$(OV_SANITIZE)

endif

# Coverage builds: each object counts which lines and branches ran (.gcda
# next to the object), scripts/ci.sh coverage sums them up

ifdef OV_COVERAGE

# atomic: the counters of code run by several threads got negative, which gcovr
# refuses
CFLAGS             += --coverage -fprofile-update=atomic
LFLAGS             += --coverage

endif

#.............................................................................

OV_PLUGINS_DIR      = src/plugins
OV_PLUGINS_PRESENT  = $(shell if [ -d $(OV_PLUGINS_DIR) ]; then echo 1; else echo 0; fi)

#.............................................................................

OV_JAVASCRIPT_VERSION_FILE=$(OPENVOCS_ROOT)/src/HTML/VERSION.js

# PYTHON configuration

OV_PYTHON_LINTER_LOG_FILE=$(OV_BUILDDIR)/python_format_errors.txt

endif # OV_MAKEFILE_CONST_INCLUDED
