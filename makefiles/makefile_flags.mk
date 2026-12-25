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
#       Shared compiler, warning, hardening, sanitizer, and coverage flags used
#       by community (makefile_const.mk) and all external modules
#       (makefile_module_const.mk).
#
#       Optional inputs before including this file:
#         OV_FLAGS_UNAME       (default: $(shell uname))
#         OV_FLAGS_MACHINE     (default: $(shell uname -m))
#         OV_FLAGS_BUILD_MODE  (default: $(OV_BUILD_MODE))
#         OV_FLAGS_PREFIX_ROOT (optional root path for -ffile-prefix-map in STRIP)
#         OV_FLAGS_EXTERN_LIBS (default on Darwin: openssl libsrtp2 opus)
#
#       Outputs:
#         OV_WERROR, OV_COMMON_CFLAGS, OV_COMMON_CFLAGS_MJ (to be used in a
#         recursive CFLAGS), OV_COMMON_LFLAGS, OV_COMMON_EXEC_LFLAGS,
#         OV_COMMON_EXTERN_LPATH, OV_COMMON_STRIP

OV_FLAGS_UNAME      ?= $(shell uname)
OV_FLAGS_MACHINE    ?= $(shell uname -m)
OV_FLAGS_BUILD_MODE ?= $(OV_BUILD_MODE)
OV_FLAGS_EXTERN_LIBS ?= openssl libsrtp2 opus

OV_FLAGS_DEBUG      := $(if $(filter-out 0 false no,$(strip $(DEBUG))),1,)
OV_FLAGS_COVERAGE   := $(if $(filter-out 0 false no,$(strip $(OV_COVERAGE))),1,)
OV_FLAGS_SANITIZE   := $(strip $(OV_SANITIZE))

OV_COMMON_CFLAGS    := -fstrict-aliasing -Wno-trigraphs
OV_COMMON_CFLAGS    += -Wall -Wextra -Wformat=2 -Wformat-security \
                       -Wnull-dereference -Wstrict-prototypes -fPIC \
                       -fvisibility=hidden

# Warnings are errors during development and CI. Package builds
# (OV_BUILD_MODE=STRIP) keep only high-risk warnings as errors so newer
# distribution compilers do not break packaging. OV_WERROR=1|0 overrides.
ifeq ($(OV_FLAGS_BUILD_MODE), STRIP)
    OV_WERROR       ?= 0
else
    OV_WERROR       ?= 1
endif

ifeq ($(OV_WERROR), 1)
    OV_COMMON_CFLAGS += -Werror
else
    OV_COMMON_CFLAGS += -Werror=format-security \
                        -Werror=implicit-function-declaration \
                        -Werror=return-type
endif

OV_COMMON_CFLAGS    += -std=c11 -D _DEFAULT_SOURCE -D _POSIX_C_SOURCE=200809
OV_COMMON_CFLAGS    += -D _XOPEN_SOURCE=500
# To make clang accept C11 '{0}' initialisation
OV_COMMON_CFLAGS    += -Wno-missing-braces

ifeq ($(OV_FLAGS_BUILD_MODE), STRIP)
ifneq (,$(strip $(OV_FLAGS_PREFIX_ROOT)))
    OV_COMMON_CFLAGS += -ffile-prefix-map=$(OV_FLAGS_PREFIX_ROOT)/=
endif
endif

OV_COMMON_EXTERN_LPATH :=
ifeq ($(OV_FLAGS_UNAME), Darwin)
    OV_COMMON_CFLAGS       += -D _DARWIN_C_SOURCE=__DARWIN_C_FULL
    OV_COMMON_CFLAGS       += $(shell pkg-config --cflags $(OV_FLAGS_EXTERN_LIBS) 2>/dev/null)
    OV_COMMON_EXTERN_LPATH := $(shell pkg-config --libs-only-L $(OV_FLAGS_EXTERN_LIBS) 2>/dev/null)
endif

# Emit per-TU compile_commands fragments when building with clang. A
# variable of its own, expanded when used: in OV_COMMON_CFLAGS (:=) $@
# would be empty here, and each compile would write .json of the
# directory instead of the fragment of its object
OV_COMMON_CFLAGS_MJ =
ifneq (,$(findstring clang,$(CC)))
    OV_COMMON_CFLAGS_MJ = -MJ $@.json
endif

# Optimization and hardening profile:
#   default:        Release (-O2 -g -D_FORTIFY_SOURCE=3 -fstack-protector-strong ...)
#   DEBUG=1:        Debug   (-O0 -DDEBUG -g)
#   OV_COVERAGE=1:  Coverage (-O0 -g --coverage)
#   OV_SANITIZE=..: Sanitizer (-O1 -g -fsanitize=...)
ifeq ($(OV_FLAGS_DEBUG),1)

    OV_COMMON_CFLAGS += -O0 -DDEBUG -g

else ifeq ($(OV_FLAGS_COVERAGE),1)

    OV_COMMON_CFLAGS += -O0 -g

else ifneq ($(OV_FLAGS_SANITIZE),)

    OV_COMMON_CFLAGS += -O1 -g

else

    # -U first: some distributions predefine _FORTIFY_SOURCE; redefinition
    # would warn and fail under -Werror. glibc < 2.34 treats level 3 as 2.
    OV_COMMON_CFLAGS += -O2 -g -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 \
                        -fstack-protector-strong -fno-strict-overflow \
                        -fno-delete-null-pointer-checks \
                        -ftrivial-auto-var-init=zero

    # Not supported by Apple clang, nor by gcc for 32-bit ARM (Raspbian)
    ifeq ($(OV_FLAGS_UNAME), Linux)
        ifneq ($(filter x86_64 aarch64,$(OV_FLAGS_MACHINE)),)
            OV_COMMON_CFLAGS += -fstack-clash-protection
        endif
        ifeq ($(OV_FLAGS_MACHINE), x86_64)
            OV_COMMON_CFLAGS += -fcf-protection=full
        endif
        ifeq ($(OV_FLAGS_MACHINE), aarch64)
            OV_COMMON_CFLAGS += -mbranch-protection=standard
        endif
    endif

endif

# The backtraces of ov_arch and test/fault follow the chain of frames there
# (the default of gcc, but not of each distribution)
ifeq ($(OV_FLAGS_UNAME), Linux)
    ifeq ($(OV_FLAGS_MACHINE), aarch64)
        OV_COMMON_CFLAGS += -fno-omit-frame-pointer
    endif
endif

OV_COMMON_STRIP       ?= strip
OV_COMMON_LFLAGS      := $(OV_COMMON_EXTERN_LPATH)
OV_COMMON_EXEC_LFLAGS :=

ifeq ($(OV_FLAGS_DEBUG),1)
    OV_COMMON_LFLAGS  += -rdynamic
endif

ifeq ($(OV_FLAGS_UNAME), Linux)
    ifneq ($(OV_FLAGS_DEBUG),1)
        ifneq ($(OV_FLAGS_COVERAGE),1)
            ifeq ($(OV_FLAGS_SANITIZE),)
                OV_COMMON_LFLAGS      += -Wl,-z,relro,-z,now,-z,noexecstack
                OV_COMMON_EXEC_LFLAGS += -pie
            endif
        endif
    endif
endif

ifneq ($(OV_FLAGS_SANITIZE),)
    OV_COMMON_CFLAGS  += -fsanitize=$(OV_FLAGS_SANITIZE) -fno-omit-frame-pointer
    ifneq (,$(findstring undefined,$(OV_FLAGS_SANITIZE)))
        OV_COMMON_CFLAGS += -fno-sanitize-recover=undefined
    endif
    OV_COMMON_LFLAGS  += -fsanitize=$(OV_FLAGS_SANITIZE)
endif

ifeq ($(OV_FLAGS_COVERAGE),1)
    # atomic: prevent negative counters in multi-threaded runs
    OV_COMMON_CFLAGS += --coverage -fprofile-update=atomic
    OV_COMMON_LFLAGS += --coverage
endif
