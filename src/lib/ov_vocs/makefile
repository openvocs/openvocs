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


L_TEST_SOURCES = $(wildcard **/**/*_test.c **/*_test.c *_test.c)
L_HEADERS      = $(wildcard include/*.h)
L_SOURCES_C    = $(wildcard **/**/*.c **/*.c *.c)
L_SOURCES      = $(filter-out $(L_TEST_SOURCES), $(L_SOURCES_C))

include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk

#-----------------------------------------------------------------------------

OV_FLAGS       += $(OV_LDAP_CFLAGS)
OV_FLAGS       += `pkg-config --cflags openssl`
OV_FLAGS       += `pkg-config --cflags libsrtp2`

#-----------------------------------------------------------------------------

OV_LIBS        = -L$(OV_LIBDIR)

OV_TEST_LIBS  += -l ov_test$(OV_EDITION)
OV_TEST_LIBS  += -l ov_mixer$(OV_EDITION)
OV_LIBS       += -l ov_log$(OV_EDITION)
OV_LIBS       += -l ov_net$(OV_EDITION)
OV_LIBS       += -l ov_value$(OV_EDITION)
OV_LIBS       += -l ov_base$(OV_EDITION)
OV_LIBS       += -l ov_loop$(OV_EDITION)
OV_LIBS       += -l ov_auth$(OV_EDITION)
OV_LIBS       += -l ov_io$(OV_EDITION)
OV_LIBS       += -l ov_media$(OV_EDITION)
OV_LIBS 	  += -l ov_ice$(OV_EDITION)
OV_LIBS       += -l ov_ice_proxy$(OV_EDITION)
OV_LIBS 	  += -l ov_ldap$(OV_EDITION)
OV_LIBS 	  += -l ov_vocs_db$(OV_EDITION)
OV_LIBS       += -l ov_license$(OV_EDITION)
OV_LIBS       += -l ov_app$(OV_EDITION)
OV_LIBS       += -l ov_encryption$(OV_EDITION)

OV_LIBS       += -l m
OV_LIBS       += -pthread

#-----------------------------------------------------------------------------

include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk
