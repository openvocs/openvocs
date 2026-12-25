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
#       Shared compilation, library, executable, test, and header-install rules
#       for external openvocs modules. Expects makefile_module_const.mk to have
#       been included first (setting OV_MOD_ACTIVE_PREFIX).

L_SRCDIRS := $(shell find . -name '*.c' -exec dirname {} \; | uniq)
VPATH     := $(L_SRCDIRS)

define _OV_DEFINE_MODULE_TARGETS
$(1)_OBJ_1               = $$(notdir $$($(1)_SRC))
$(1)_OBJ_2               = $$(addprefix $$($(1)_OBJDIR)/$$($(1)_DIRNAME)/,$$($(1)_OBJ_1))
$(1)_OBJ                 = $$(patsubst %.c,%.o,$$($(1)_OBJ_2))
$(1)_DEP                 = $$(patsubst %.c,%.d,$$($(1)_SRC))
$(1)_OBJ_EXEC            = $$(addprefix $$($(1)_OBJDIR)/$$($(1)_DIRNAME)/,$$(patsubst %,%.o,$$(notdir $$($(1)_EXECUTABLE))))
$(1)_OBJ_TEST            = $$(addprefix $$($(1)_OBJDIR)/$$($(1)_DIRNAME)/,$$(patsubst %.c,%.o,$$(notdir $$($(1)_TEST_SOURCES))))
$(1)_OBJ_IF_TEST         = $$(addprefix $$($(1)_OBJDIR)/$$($(1)_DIRNAME)/,$$(patsubst %.c,%.o,$$(notdir $$($(1)_TEST_IF_SRC))))

$(1)_STATIC              = $$($(1)_LIBDIR)/$$($(1)_LIBNAME)$$($(1)_EDITION).a

$(1)_SHARED_LINKER_NAME  = $$($(1)_LIBNAME)$$($(1)_EDITION).so
$(1)_SHARED_SONAME       = $$($(1)_SHARED_LINKER_NAME).$$($(1)_VERSION_MAJOR).$$($(1)_VERSION_MINOR)
$(1)_SHARED_REAL         = $$($(1)_SHARED_LINKER_NAME).$$($(1)_VERSION)
$(1)_SHARED              = $$($(1)_LIBDIR)/$$($(1)_SHARED_REAL) $$($(1)_LIBDIR)/$$($(1)_SHARED_LINKER_NAME) $$($(1)_LIBDIR)/$$($(1)_SHARED_SONAME)

$(1)_TEST_RESOURCE       = $$(wildcard resources/test/*)
$(1)_TEST_RESOURCE_TARGET = $$(addprefix $$($(1)_TEST_RESOURCE_DIR)/,$$(notdir $$($(1)_TEST_RESOURCE)))

all                  : target_prepare target_build_all target_install
target_build_all     : target_sources
target_sources       : $$($(1)_TARGET)
depend               : target_depend
target_install       : target_install_header
target_test          : $$($(1)_TEST_RESOURCE) $$($(1)_TEST_RESOURCE_TARGET) $$($(1)_TEST_TARGET) $$($(1)_OBJ_IF_TEST) $$($(1)_OBJ_TEST)
test                 : all target_test
install              : target_system_install
uninstall            : target_system_uninstall

#-----------------------------------------------------------------------------
# Compile rules (%_test.o and %_test_interface.o before %.o for GNU Make 4)
#-----------------------------------------------------------------------------

$$($(1)_OBJDIR)/$$($(1)_DIRNAME)/%_test.o : %_test.c $$($(1)_OBJ_IF_TEST)
	@echo "[CC     ] $$<"
	@mkdir -p $$(@D)
	$$($(1)_QUIET)$$(CC) $$(BUILD_DEFINITIONS) $$(TEST_DEFINITIONS) \
		$$(CFLAGS) $$($(1)_FLAGS) -MMD -MP -c $$< -o $$@

$$($(1)_OBJDIR)/$$($(1)_DIRNAME)/%_test_interface.o : %_test_interface.c $$($(1)_TEST_IF_SRC)
	@echo "[CC     ] $$<"
	@mkdir -p $$(@D)
	$$($(1)_QUIET)$$(CC) $$(BUILD_DEFINITIONS) $$(TEST_DEFINITIONS) \
		$$(CFLAGS) $$($(1)_FLAGS) -MMD -MP -c $$< -o $$@

$$($(1)_OBJDIR)/$$($(1)_DIRNAME)/%.o : %.c
	@echo "[CC     ] $$<"
	@mkdir -p $$(@D)
	$$($(1)_QUIET)$$(CC) $$(BUILD_DEFINITIONS) \
		$$(CFLAGS) $$($(1)_FLAGS) -MMD -MP -c $$< -o $$@

$$($(1)_TESTDIR)/$$($(1)_DIRNAME)/%_test.run : $$($(1)_OBJDIR)/$$($(1)_DIRNAME)/%_test.o $$($(1)_OBJ_IF_TEST) $$($(1)_OBJ)
	@mkdir -p $$(@D)
	$$(eval NO_SELF_DEPENDENCY := $$(filter-out $$(<:%_test.o=%.o), $$($(1)_OBJ)))
	$$(eval NO_SELF_DEPENDENCY := $$(filter-out $$($(1)_OBJ_EXEC), $$(NO_SELF_DEPENDENCY)))
	$$($(1)_QUIET)$$(CC) -o $$@ $$< $$(NO_SELF_DEPENDENCY) $$(LFLAGS) $$($(1)_RPATH_TEST) $$($(1)_LIBS)
	@echo "[TEST EXEC] $$(notdir $$@) created"

$$($(1)_TEST_RESOURCE_TARGET): target_test_resource_prepare $$($(1)_TEST_RESOURCE)
	$$($(1)_QUIET)cp -r $$($(1)_TEST_RESOURCE) $$($(1)_TEST_RESOURCE_DIR)/

-include $$($(1)_OBJDIR)/$$($(1)_DIRNAME)/*.d

#-----------------------------------------------------------------------------
# Libraries and executables
#-----------------------------------------------------------------------------

$$($(1)_STATIC): $$($(1)_OBJ)
	$$($(1)_QUIET)ar rcs $$($(1)_STATIC) $$($(1)_OBJ)
	$$($(1)_QUIET)ranlib $$($(1)_STATIC)
	@echo "[STATIC ] $$(notdir $$($(1)_STATIC)) created"

$$($(1)_LIBDIR)/$$($(1)_SHARED_REAL): $$($(1)_OBJ)
ifeq ($$($(1)_UNAME), Linux)
	$$($(1)_QUIET)$$(CC) -shared -o $$@ $$($(1)_OBJ) $$(LFLAGS) $$($(1)_RPATH_LIB) \
		-Wl,-soname,$$($(1)_SHARED_SONAME) \
		-Wl,--defsym -Wl,__$(1)_LD_VERSION=0x$$($(1)_VERSION_HEX) \
		-Wl,--defsym -Wl,__$(1)_LD_EDITION=0x$$($(1)_EDITION) \
		$$($(1)_LIBS)
else ifeq ($$($(1)_UNAME), Darwin)
	$$($(1)_QUIET)$$(CC) -shared -o $$@ $$($(1)_OBJ) $$(LFLAGS) \
		-install_name $$($(1)_LIBDIR)/$$($(1)_SHARED_SONAME) \
		-compatibility_version $$($(1)_VERSION_MAJOR).$$($(1)_VERSION_MINOR).0 \
		-current_version $$($(1)_VERSION) \
		$$($(1)_LIBS)
else
	@echo "[SHARED ] OS $$($(1)_UNAME) unsupported yet."
endif
ifneq (,$$(filter STRIP,$$($(1)_BUILD_MODE) $$(OV_BUILD_MODE)))
	$$($(1)_QUIET)$$($(1)_STRIP) $$@
endif
	@echo "[SHARED ] $$(notdir $$@) created"

$$($(1)_LIBDIR)/$$($(1)_SHARED_LINKER_NAME): $$($(1)_LIBDIR)/$$($(1)_SHARED_REAL)
	$$($(1)_QUIET)cd $$($(1)_LIBDIR) && $$($(1)_SYMLINK) $$($(1)_SHARED_REAL) $$($(1)_SHARED_LINKER_NAME)
	@echo "[LINK   ] $$(notdir $$@) created"

$$($(1)_LIBDIR)/$$($(1)_SHARED_SONAME): $$($(1)_LIBDIR)/$$($(1)_SHARED_REAL)
	$$($(1)_QUIET)cd $$($(1)_LIBDIR) && $$($(1)_SYMLINK) $$($(1)_SHARED_REAL) $$($(1)_SHARED_SONAME)
	@echo "[LINK   ] $$(notdir $$@) created"

$$($(1)_EXECUTABLE): $$($(1)_OBJ)
	$$($(1)_QUIET)$$(CC) -o $$($(1)_EXECUTABLE) $$($(1)_OBJ) $$(LFLAGS) $$($(1)_EXEC_LFLAGS) $$($(1)_RPATH_BIN) $$($(1)_LIBS)
ifneq (,$$(filter STRIP,$$($(1)_BUILD_MODE) $$(OV_BUILD_MODE)))
	$$($(1)_QUIET)$$($(1)_STRIP) $$($(1)_EXECUTABLE)
endif
	@echo "[EXEC   ] $$(notdir $$($(1)_EXECUTABLE)) created"

#-----------------------------------------------------------------------------
# Helper targets
#-----------------------------------------------------------------------------

target_test_resource_prepare:
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_TEST_RESOURCE_DIR) $$($(1)_NUL_STDERR)

target_depend:
	@echo "[DEPEND ] generated automagically, skipped"

target_install_header:
	$$($(1)_QUIET)l_target=$$($(1)_BUILDDIR)/include/$$($(1)_DIRNAME); \
	$$($(1)_MKDIR) $$$$l_target; \
	for f in $$($(1)_HDR); do \
	  l_base=`basename $$$$f`; \
	  test -L $$$$l_target/$$$$l_base || \
	  $$($(1)_SYMLINK) $$(CURDIR)/$$$$f $$$$l_target/$$$$l_base; \
	done; \
	echo "[INSTALL] symlinks created"

target_system_install: $$($(1)_EXECUTABLE)
	sudo cp $$($(1)_EXECUTABLE) $$($(1)_INSTALLDIR)/$$(notdir $$($(1)_EXECUTABLE))
	@echo "[INSTALLED AS] $$($(1)_INSTALLDIR)/$$(notdir $$($(1)_EXECUTABLE))"

target_system_uninstall:
	sudo rm -f $$($(1)_INSTALLDIR)/$$(notdir $$($(1)_EXECUTABLE))
	@echo "[UNINSTALLED] $$($(1)_INSTALLDIR)/$$(notdir $$($(1)_EXECUTABLE))"

target_prepare:
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_OBJDIR)               $$($(1)_NUL_STDERR)
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_OBJDIR)/$$($(1)_DIRNAME) $$($(1)_NUL_STDERR)
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_TESTDIR)/$$($(1)_DIRNAME) $$($(1)_NUL_STDERR)
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_LIBDIR)               $$($(1)_NUL_STDERR)
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_BINDIR)               $$($(1)_NUL_STDERR)
	$$($(1)_QUIET)$$($(1)_MKDIR) $$($(1)_PLUGINDIR)            $$($(1)_NUL_STDERR)
	$$($(1)_QUIET)for key in $$($(1)_TEST_CERT_ONE_KEY) $$($(1)_TEST_CERT_TWO_KEY); do \
		[ ! -f "$$$$key" ] || [ -L "$$$$key" ] || chmod go-rwx "$$$$key"; \
	done
endef

$(eval $(call _OV_DEFINE_MODULE_TARGETS,$(OV_MOD_ACTIVE_PREFIX)))
