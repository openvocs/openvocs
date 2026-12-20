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
#       Compile-time embedded Ed25519 public key:
#
#           make OV_LICENSE_PUBLIC_KEY_FILE=/path/to/public.pem
#
#       When OV_LICENSE_PUBLIC_KEY_FILE is set, the PEM contents are compiled
#       directly into libov_license so verification uses the embedded key and
#       cannot be bypassed by replacing a file on disk.
#
#       ------------------------------------------------------------------------

L_TEST_SOURCES = $(wildcard **/**/*_test.c **/*_test.c *_test.c)
L_HEADERS      = $(wildcard include/*.h)
L_SOURCES_C    = $(wildcard **/**/*.c **/*.c *.c)
L_SOURCES      = $(filter-out $(L_TEST_SOURCES), $(L_SOURCES_C))

include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk

#-----------------------------------------------------------------------------

OV_FLAGS       += `pkg-config --cflags openssl`

OV_LICENSE_EMBEDDED_HDR := $(OV_OBJDIR)/$(OV_DIRNAME)/ov_license_embedded_key.h

ifdef OV_LICENSE_PUBLIC_KEY_FILE
OV_FLAGS       += -DOV_LICENSE_HAS_EMBEDDED_KEY_HEADER -I$(OV_OBJDIR)/$(OV_DIRNAME)
endif

#-----------------------------------------------------------------------------

OV_LIBS        = -L$(OV_LIBDIR)
OV_LIBS       += -l ov_value$(OV_EDITION)
OV_LIBS       += -l ov_base$(OV_EDITION)
OV_LIBS       += -l ov_log$(OV_EDITION)
OV_LIBS       += -l ov_arch$(OV_EDITION)
OV_TEST_LIBS  += -l ov_test$(OV_EDITION)
OV_LIBS       += -l m
OV_LIBS       += -pthread
OV_LIBS       += `pkg-config --libs openssl`

#-----------------------------------------------------------------------------

include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk

ifdef OV_LICENSE_PUBLIC_KEY_FILE
$(OV_LICENSE_EMBEDDED_HDR): $(OV_LICENSE_PUBLIC_KEY_FILE)
	@echo "[KEY    ] embedding public key from $<"
	@mkdir -p $(@D)
	@awk 'BEGIN { print "#define OV_LICENSE_EMBEDDED_PUBLIC_KEY \\" } \
	      { gsub(/\\/, "\\\\"); gsub(/"/, "\\\""); printf "    \"%s\\n\" \\\n", $$0 } \
	      END { print "    \"\"" }' "$<" > "$@"

$(OV_OBJ) $(OV_OBJ_TEST): $(OV_LICENSE_EMBEDDED_HDR)
endif
