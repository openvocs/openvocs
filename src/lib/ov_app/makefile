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
L_SOURCES      = $(filter-out $(L_TEST_SOURCES) test_plugin/%, $(L_SOURCES_C))

include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk

#-----------------------------------------------------------------------------

OV_FLAGS       += $(OV_LDAP_CFLAGS)
OV_FLAGS       += `pkg-config --cflags openssl`

#-----------------------------------------------------------------------------

OV_LIBS        = -L$(OV_LIBDIR)

OV_TEST_LIBS  += -l ov_test$(OV_EDITION)
OV_LIBS       += -l ov_arch$(OV_EDITION)
OV_LIBS       += -l ov_log$(OV_EDITION)
OV_LIBS       += -l ov_base$(OV_EDITION)
OV_LIBS       += -l ov_value$(OV_EDITION)
OV_LIBS       += -l ov_net$(OV_EDITION)
OV_LIBS       += -l ov_io$(OV_EDITION)
OV_LIBS       += -l ov_auth$(OV_EDITION)
OV_LIBS       += -l ov_vocs_db$(OV_EDITION)
OV_LIBS       += -l ov_ldap$(OV_EDITION)
OV_LIBS       += -l ov_webauthn$(OV_EDITION)
OV_LIBS       += -l ov_license$(OV_EDITION)
OV_LIBS       += -l ov_os$(OV_EDITION)

OV_LIBS       += -ldl
OV_LIBS       += -l m
OV_LIBS       += -pthread

OV_LIBS       += `pkg-config --libs openssl`
OV_LIBS       += $(OV_LDAP_LIBS)


#-----------------------------------------------------------------------------

include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk

#-----------------------------------------------------------------------------
# A plugin in a shared object - the tests of the plugins load it.
# It is built for the tests only and never installed.

OV_APP_TEST_PLUGIN = $(OV_TESTDIR)/$(OV_DIRNAME)/plugins/ov_app_test_plugin.so \
	$(OV_TESTDIR)/$(OV_DIRNAME)/plugins/ov_app_test_plugin_v4.so

# the functions of the libraries are the ones of the process
ifeq ($(OV_UNAME), Darwin)
OV_APP_TEST_PLUGIN_FLAGS = -undefined dynamic_lookup
else
$(OV_TESTDIR)/$(OV_DIRNAME)/ov_app_plugins_test.run : LFLAGS += -rdynamic
endif

target_test         : $(OV_APP_TEST_PLUGIN)

$(OV_APP_TEST_PLUGIN): test_plugin/ov_app_test_plugin.c include/ov_app_plugin.h \
	test_plugin/ov_app_plugin_v4.h

$(OV_APP_TEST_PLUGIN): $(OV_TESTDIR)/$(OV_DIRNAME)/plugins/%.so: test_plugin/%.c
	@echo "[CC     ] $<"
	$(OV_QUIET)$(OV_MKDIR) $(dir $@)
	$(OV_QUIET)$(CC) $(BUILD_DEFINITIONS) $(CFLAGS) $(OV_FLAGS) -shared \
		$(OV_APP_TEST_PLUGIN_FLAGS) -o $@ $<
	@# loaded only if nobody but this user may write to it (umask 002)
	$(OV_QUIET)chmod 0755 $(dir $@) $@
	@echo "[PLUGIN ] $(notdir $@) created"
