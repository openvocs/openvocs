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

#-----------------------------------------------------------------------------
# Local source file overrides

L_TEST_SOURCES =
L_HEADERS      =
L_SOURCES_C    =
L_SOURCES      =

#-----------------------------------------------------------------------------

include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk

#-----------------------------------------------------------------------------

OV_FLAGS      += `pkg-config --cflags opus`

#-----------------------------------------------------------------------------

OV_LIBS        = -L$(OV_LIBDIR)

OV_LIBS       += -l ov_log$(OV_EDITION)
OV_TEST_LIBS  += -l ov_test$(OV_EDITION)
OV_LIBS       += -l ov_value$(OV_EDITION)
OV_LIBS       += -l ov_base$(OV_EDITION)
OV_LIBS       += -l ov_arch$(OV_EDITION)
OV_LIBS       += -l ov_pcm16s$(OV_EDITION)
OV_LIBS       += -l ov_mp3$(OV_EDITION)
OV_LIBS       += -l ov_amr_wb$(OV_EDITION)

OV_LIBS       += `pkg-config --libs opus`

OV_LIBS       += -lm
OV_LIBS       += -pthread

OV_LIBS       += -ldl

#-----------------------------------------------------------------------------

include ../../../makefiles/makefile_targets.mk

#-----------------------------------------------------------------------------
# A codec in a shared object - the tests of the codec factory load it.
# It is built for the tests only and never installed.

OV_CODEC_TEST_PLUGIN = $(OV_TESTDIR)/$(OV_DIRNAME)/plugins/ov_codec_test_plugin.so

# The same with openvocs_plugin_codec_version, the one supported (see
# OV_CODEC_PLUGIN_VERSION) and another one. Not below plugins/, which the tests
# load as a whole.
OV_CODEC_TEST_PLUGIN_DIR_VERSION = $(OV_TESTDIR)/$(OV_DIRNAME)/plugins_version
OV_CODEC_TEST_PLUGINS_VERSION = \
	$(OV_CODEC_TEST_PLUGIN_DIR_VERSION)/version_1.so \
	$(OV_CODEC_TEST_PLUGIN_DIR_VERSION)/version_9999.so

target_test         : $(OV_CODEC_TEST_PLUGIN) $(OV_CODEC_TEST_PLUGINS_VERSION)

$(OV_CODEC_TEST_PLUGINS_VERSION): $(OV_CODEC_TEST_PLUGIN_DIR_VERSION)/version_%.so: test_plugin/ov_codec_test_plugin.c include/ov_codec.h
	@echo "[CC     ] $< (version $*)"
	$(OV_QUIET)$(OV_MKDIR) $(dir $@)
	$(OV_QUIET)$(CC) $(BUILD_DEFINITIONS) $(CFLAGS) $(OV_FLAGS) -D OV_CODEC_TEST_PLUGIN_VERSION=$* -shared -o $@ $<
	$(OV_QUIET)chmod 0755 $@
	@echo "[PLUGIN ] $(notdir $@) created"

$(OV_CODEC_TEST_PLUGIN): test_plugin/ov_codec_test_plugin.c include/ov_codec.h
	@echo "[CC     ] $<"
	$(OV_QUIET)$(OV_MKDIR) $(dir $@)
	$(OV_QUIET)$(CC) $(BUILD_DEFINITIONS) $(CFLAGS) $(OV_FLAGS) -shared -o $@ $<
	$(OV_QUIET)chmod 0755 $@
	@echo "[PLUGIN ] $(notdir $@) created"
