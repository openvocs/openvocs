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
#       This file will be included by a module's makefile.
#
#       ------------------------------------------------------------------------

# OV_OBJ              = $(patsubst %.c,%.o,$(OV_SRC))
OV_OBJ_1            = $(notdir $(OV_SRC))
OV_OBJ_2            = $(addprefix $(OV_OBJDIR)/$(OV_DIRNAME)/,$(OV_OBJ_1))
OV_OBJ              = $(patsubst %.c,%.o,$(OV_OBJ_2))
OV_DEP              = $(patsubst %.c,%.d,$(OV_SRC))
OV_OBJ_EXEC         = $(addprefix $(OV_OBJDIR)/$(OV_DIRNAME)/,$(patsubst %,%.o,$(notdir $(OV_EXECUTABLE))))
OV_OBJ_TEST         = $(addprefix $(OV_OBJDIR)/$(OV_DIRNAME)/,$(patsubst %.c,%.o,$(notdir $(OV_TEST_SOURCES))))
OV_OBJ_IF_TEST      = $(addprefix $(OV_OBJDIR)/$(OV_DIRNAME)/,$(patsubst %.c,%.o,$(notdir $(OV_TEST_IF_SRC))))

# Linked to each test program, never to a library or an executable
OV_OBJ_TEST_CERT    = $(OV_OBJDIR)/$(OV_DIRNAME)/ov_test_certificate.o

OV_STATIC           = $(OV_LIBDIR)/$(OV_LIBNAME)$(OV_EDITION).a

OV_SHARED_LINKER_NAME = $(OV_LIBNAME)$(OV_EDITION).so
# With the minor release: only its patch releases have the same ABI. What was
# built with another one is refused by the loader, it would use other structs
# (scripts/test_module_line.sh). The same name in makefile_lib.mk, _localdist.mk
OV_SHARED_SONAME      = $(OV_SHARED_LINKER_NAME).$(OV_VERSION_MAJOR).$(OV_VERSION_MINOR)
OV_SHARED_REAL        = $(OV_SHARED_LINKER_NAME).$(OV_VERSION)
OV_SHARED             = $(OV_LIBDIR)/$(OV_SHARED_REAL) $(OV_LIBDIR)/$(OV_SHARED_LINKER_NAME) $(OV_LIBDIR)/$(OV_SHARED_SONAME)

OV_TEST_RESOURCE        = $(wildcard resources/test/*)
OV_TEST_RESOURCE_TARGET = $(addprefix $(OV_TEST_RESOURCE_DIR)/,$(notdir $(OV_TEST_RESOURCE)))

L_SRCDIRS          := $(shell find . -name '*.c' -exec dirname {} \; | uniq)
VPATH              := $(L_SRCDIRS)

all                 : target_prepare target_build_all target_install
target_build_all    : target_sources $(OV_JAVASCRIPT_VERSION_FILE)
target_sources      : $(OV_TARGET)
depend              : target_depend
target_install      : target_install_header
target_test         : $(OV_TEST_RESOURCE) $(OV_TEST_RESOURCE_TARGET) $(OV_TEST_TARGET) $(OV_OBJ_IF_TEST)  $(OV_OBJ_TEST)
test 				: all target_test
install 			: target_system_install
uninstall           : target_system_uninstall

#-----------------------------------------------------------------------------
# Targets
#-----------------------------------------------------------------------------

# Tests cut strings and pass wrong lengths on purpose, which gcc reports
# when it optimizes (-Wformat-truncation, -Wstringop-overflow, -Warray-bounds). Off for the
# tests only, and only if the compiler knows the options (clang does not
# know all of them and fails on an option it does not know).
#
# -Wnull-dereference is off for them too: a test uses the result of a cast
# right after it asserted it, which gcc does not follow if it instruments
# for the thread sanitizer. The objects of the libraries keep the warning.
OV_TEST_NOWARN_OPTIONS := -Wno-format-truncation -Wno-stringop-overflow \
	-Wno-stringop-truncation -Wno-array-bounds -Wno-restrict \
	-Wno-null-dereference
OV_TEST_NOWARN := $(shell echo 'int ov;' | $(CC) -Werror \
	$(OV_TEST_NOWARN_OPTIONS) -x c -c - -o /dev/null 2>/dev/null \
	&& echo "$(OV_TEST_NOWARN_OPTIONS)")

# A static pattern rule, which names the objects of the tests: GNU make 4
# built the first test of a module by the rule of the sources of the
# library below (without TEST_DEFINITIONS), as it looked for a way to
# build the first test program before it knew of its object.
ifneq ($(strip $(OV_OBJ_TEST)),)
$(OV_OBJ_TEST) : $(OV_OBJDIR)/$(OV_DIRNAME)/%_test.o : %_test.c $(OV_OBJ_IF_TEST)
	@echo "[CC     ] $<"
	@mkdir -p $(@D)
	$(OV_QUIET)$(CC) \
		$(BUILD_DEFINITIONS) \
		$(TEST_DEFINITIONS) \
		$(CFLAGS) $(OV_FLAGS) $(OV_TEST_NOWARN) -MMD -MP -c $< -o $@
endif

$(OV_OBJDIR)/$(OV_DIRNAME)/%_test_interface.o : %_test_interface.c
	@echo "[CC     ] $<"
	@mkdir -p $(@D)
	$(OV_QUIET)$(CC) $(BUILD_DEFINITIONS) $(TEST_DEFINITIONS) \
	 $(CFLAGS) $(OV_FLAGS) -MMD -MP -c $< -o $@

# (its directory is made here, by who builds: who runs a test may be root)
$(OV_OBJ_TEST_CERT) : $(OPENVOCS_ROOT)/test/certificate/ov_test_certificate.c
	@mkdir -p $(@D) $(OV_TEST_CERT_DIR)
	$(OV_QUIET)$(CC) \
		-D OV_TEST_CERT_SOURCE_DIR='"$(OV_TEST_CERT_SOURCE_DIR)"' \
		-D OV_TEST_CERT_DIR='"$(OV_TEST_CERT_DIR)"' \
		$(CFLAGS) $(OV_FLAGS) -MMD -MP -c $< -o $@

$(OV_OBJDIR)/$(OV_DIRNAME)/%.o : %.c
	@echo "[CC     ] $<"
	@mkdir -p $(@D)
	$(OV_QUIET)$(CC) $(BUILD_DEFINITIONS) \
	$(CFLAGS) -Wmissing-prototypes $(OV_FLAGS) -MMD -MP -c $< -o $@

# Tests MUST run against the libraries of this build, not installed ones
# (e.g. in /lib) the loader picks without LD_LIBRARY_PATH. RPATH, not the
# newer RUNPATH: RUNPATH only applies to the direct dependencies of the
# test, libraries loaded by those would still come from /lib.
ifeq ($(OV_UNAME), Linux)
OV_TEST_RPATH = -Wl,--disable-new-dtags,-rpath,$(OV_LIBDIR)
endif

$(OV_TESTDIR)/$(OV_DIRNAME)/%_test.run : $(OV_OBJDIR)/$(OV_DIRNAME)/%_test.o $(OV_OBJ_IF_TEST) $(OV_OBJ) $(OV_OBJ_TEST_CERT)
	@mkdir -p $(@D)
	$(eval NO_SELF_DEPENDENCY := $(filter-out $(<:%_test.o=%.o) , $(OV_OBJ)))
	$(eval NO_SELF_DEPENDENCY := $(filter-out $(OV_OBJ_EXEC) , $(NO_SELF_DEPENDENCY)))
	$(eval EXTRA_TEST_IF_OBJ := $(filter-out $(NO_SELF_DEPENDENCY) $(<:%_test.o=%.o) , $(OV_OBJ_IF_TEST)))
	$(OV_QUIET)$(CC) -o $@  $< $(NO_SELF_DEPENDENCY) $(EXTRA_TEST_IF_OBJ) $(OV_OBJ_TEST_CERT) $(LFLAGS) $(OV_LIBS) $(OV_TEST_LIBS) \
		$(OV_TEST_RPATH)
	@echo "[TEST EXEC] $(notdir $@ ) created"

# ... will create the directory for the resources and copy resources
$(OV_TEST_RESOURCE_TARGET): target_test_resource_prepare $(OV_TEST_RESOURCE)
	$(OV_QUIET)cp -rf resources/test/$(notdir $@) $(OV_TEST_RESOURCE_DIR)/

#-----------------------------------------------------------------------------

-include $(OV_OBJDIR)/$(OV_DIRNAME)/*.d

#-----------------------------------------------------------------------------
$(OV_STATIC):  $(OV_OBJ)
	$(OV_QUIET)ar rcs $(OV_STATIC) $(OV_OBJ)
	$(OV_QUIET)ranlib $(OV_STATIC)
	@echo "[STATIC ] $(notdir $(OV_STATIC)) created"

#-----------------------------------------------------------------------------

# macOS: a library or program linked to this one refuses one with a lower
# compatibility version. In a line with long term support a module built with
# one patch release runs with each other one: X.Y.0 there (abi/lts_lines). It
# looks for the name given here, which has no patch as the soname of Linux.
ifeq ($(OV_UNAME), Darwin)
OV_VERSION_COMPATIBLE := $(if $(shell bash $(OPENVOCS_ROOT)/scripts/lts_line.sh $(OV_VERSION) 2>/dev/null && echo lts),$(OV_VERSION_MAJOR).$(OV_VERSION_MINOR).0,$(OV_VERSION))
endif

$(OV_LIBDIR)/$(OV_SHARED_REAL): $(OV_OBJ)
ifeq ($(OV_UNAME), Linux)
	$(OV_QUIET)$(CC) -shared -o $@ $(OV_OBJ) $(LFLAGS) \
		-Wl,-soname,$(OV_SHARED_SONAME) \
		-Wl,--defsym -Wl,__OV_LD_VERSION=0x$(OV_VERSION_HEX) \
		-Wl,--defsym -Wl,__OV_LD_EDITION=0x$(OV_EDITION) \
		$(OV_LIBS)
else ifeq ($(OV_UNAME), Darwin)
	$(OV_QUIET)$(CC) -shared -o $@ $(OV_OBJ) $(LFLAGS) \
		-install_name $(OV_LIBDIR)/$(OV_SHARED_SONAME) \
		-compatibility_version $(OV_VERSION_COMPATIBLE) \
		-current_version $(OV_VERSION) \
		$(OV_LIBS)
else
	@echo "[SHARED ] OS $(OV_UNAME) unsupported yet."
endif
ifeq ($(OV_BUILD_MODE), STRIP)
	$(OV_QUIET)$(OV_STRIP) $@
endif
	@echo "[SHARED ] $(notdir $@) created"

#-----------------------------------------------------------------------------

$(OV_LIBDIR)/$(OV_SHARED_LINKER_NAME): $(OV_LIBDIR)/$(OV_SHARED_REAL)
	$(OV_QUIET)cd $(OV_LIBDIR) && $(OV_SYMLINK) $(OV_SHARED_REAL) $(OV_SHARED_LINKER_NAME)
	@echo "[LINK   ] $(notdir $@) created"

#-----------------------------------------------------------------------------

$(OV_LIBDIR)/$(OV_SHARED_SONAME): $(OV_LIBDIR)/$(OV_SHARED_REAL)
	$(OV_QUIET)cd $(OV_LIBDIR) && $(OV_SYMLINK) $(OV_SHARED_REAL) $(OV_SHARED_SONAME)
	@echo "[LINK   ] $(notdir $@) created"

#-----------------------------------------------------------------------------

$(OV_EXECUTABLE): $(OV_OBJ)
	$(OV_QUIET)$(CC) -o $(OV_EXECUTABLE) $(OV_OBJ) $(LFLAGS) $(OV_EXEC_LFLAGS) $(OV_LIBS)
ifeq ($(OV_BUILD_MODE), STRIP)
	$(OV_QUIET)$(OV_STRIP) $(OV_EXECUTABLE)
endif
	@echo "[EXEC   ] $(notdir $(OV_EXECUTABLE)) created"

#-----------------------------------------------------------------------------

target_test_resource_prepare:
	$(OV_QUIET)$(OV_MKDIR) $(OV_TEST_RESOURCE_DIR) $(OV_NUL_STDERR)

#-----------------------------------------------------------------------------
target_depend:
	@echo "[DEPEND ] generated automagically, skipped"
#	@echo "[DEPEND ] CURDIR         : $(CURDIR)"
#	@echo "[DEPEND ] OV_BUILDDIR    : $(OV_BUILDDIR)"
#	@echo "[DEPEND ] OV_DIRNAME     : $(OV_DIRNAME)"
#

#-----------------------------------------------------------------------------
target_install_header:
	$(OV_QUIET)if [ -n "$(OV_HDR)" ]; then \
	  l_target=$(OV_BUILDDIR)/include/$(OV_DIRNAME); \
	  $(OV_MKDIR) $$l_target; \
	  for f in $(OV_HDR); do \
	    l_base=`basename $$f`; \
	    test -e $$l_target/$$l_base || \
	    $(OV_SYMLINK) $(abspath $$f) $$l_target/$$l_base; \
	  done; \
	  echo "[INSTALL] symlinks created"; \
	fi

#-----------------------------------------------------------------------------

target_system_install: $(OV_EXECUTABLE)
	sudo cp $(OV_EXECUTABLE) $(OV_INSTALLDIR)/$(notdir $(OV_EXECUTABLE))
	@echo "[INSTALLED AS] $(OV_INSTALLDIR)/$(notdir $(OV_EXECUTABLE))"

#-----------------------------------------------------------------------------

target_system_uninstall:
	sudo rm -f $(OV_INSTALLDIR)/$(notdir $(OV_EXECUTABLE))
	@echo "[UNINSTALLED] $(OV_INSTALLDIR)/$(notdir $(OV_EXECUTABLE))"

#-----------------------------------------------------------------------------
target_prepare:
	$(OV_QUIET)$(OV_MKDIR) $(OV_OBJDIR)               $(OV_NUL_STDERR)
	$(OV_QUIET)$(OV_MKDIR) $(OV_OBJDIR)/$(OV_DIRNAME) $(OV_NUL_STDERR)
	$(OV_QUIET)$(OV_MKDIR) $(OV_TESTDIR)/$(OV_DIRNAME) $(OV_NUL_STDERR)
	$(OV_QUIET)$(OV_MKDIR) $(OV_LIBDIR)               $(OV_NUL_STDERR)
	$(OV_QUIET)$(OV_MKDIR) $(OV_BINDIR)               $(OV_NUL_STDERR)
	$(OV_QUIET)$(OV_MKDIR) $(OV_PLUGINDIR)            $(OV_NUL_STDERR)

#-----------------------------------------------------------------------------
# by its content: the times of the files of a checkout tell nothing
.PHONY: target_version_file
target_version_file:

$(OV_JAVASCRIPT_VERSION_FILE): target_version_file
	$(OV_QUIET)grep -sqxF 'VERSION_NUMBER = "$(OV_VERSION)";' $@ || { echo "// Auto-Generated - DO NOT MODIFY" > $@ && echo 'VERSION_NUMBER = "$(OV_VERSION)";' >> $@; }
