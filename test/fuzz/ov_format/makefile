# -*- Makefile -*-
#       ------------------------------------------------------------------------
#
#       Copyright 2026 German Aerospace Center DLR e.V. (GSOC)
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
#       Fuzzers for the formats of ov_format. See README.md.
#
#       make                    build the fuzzers (clang with libFuzzer)
#       make run                run each fuzzer for FUZZ_SECONDS
#       make run-pcap           run one fuzzer
#       make replay             run the seeds and the corpus found so far once
#       make FUZZ_ENGINE=standalone replay
#                               the same without libFuzzer, e.g. with gcc
#
#       ------------------------------------------------------------------------

ROOT         := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
HERE         := $(ROOT)/test/fuzz/ov_format
# fuzz.h and standalone.c are shared with the fuzzers of ov_base
SHARED       := $(ROOT)/test/fuzz/ov_base

UNAME        := $(shell uname)
FUZZ_CC      ?= clang
ifndef FUZZ_ENGINE
HAVE_LIBFUZZER := $(shell printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long s){(void)d;(void)s;return 0;}\n' | $(FUZZ_CC) -x c -fsanitize=fuzzer - -o /dev/null 2>/dev/null && echo yes)
FUZZ_ENGINE  := $(if $(HAVE_LIBFUZZER),libfuzzer,standalone)
endif
FUZZ_SECONDS ?= 60
FUZZ_JOBS    ?= 1
FUZZ_MAX_LEN ?= 4096

TARGETS      := pcap frame wav ogg ogg_opus ogg_write crypt

OUT          := $(ROOT)/build/fuzz/ov_format/$(FUZZ_ENGINE)
OBJ          := $(OUT)/obj
BIN          := $(OUT)/bin
# What the fuzzers find is kept outside of the repository
CORPUS       := $(ROOT)/build/fuzz/ov_format/corpus

ifeq ($(FUZZ_ENGINE), libfuzzer)
SAN_COMPILE  := -fsanitize=fuzzer-no-link,address,undefined
SAN_LINK     := -fsanitize=fuzzer,address,undefined
DRIVER       :=
else
SAN_COMPILE  := -fsanitize=address,undefined
SAN_LINK     := -fsanitize=address,undefined
DRIVER       := $(OBJ)/standalone.o
endif

# The libraries the formats are part of, compiled with the sanitizers.
# The codec format is left out: it needs ov_codec and what that one links.
NOT_BUILT    := %/ov_format_codec.c
LIBS         := ov_arch ov_log ov_base ov_value ov_net ov_rtp ov_format
LIB_SOURCES  := $(foreach lib,$(LIBS),\
                $(filter-out %_test.c %_test_fixture.c $(NOT_BUILT),$(shell find $(ROOT)/src/lib/$(lib) -name '*.c' ! -path '*/test_plugin/*')))
LIB_OBJECTS  := $(patsubst $(ROOT)/src/lib/%.c,$(OBJ)/lib/%.o,$(LIB_SOURCES))

DEFINITIONS  := -D _DEFAULT_SOURCE -D _POSIX_C_SOURCE=200809 -D _XOPEN_SOURCE=500 \
                $(if $(filter Darwin,$(UNAME)),-D _DARWIN_C_SOURCE=__DARWIN_C_FULL) \
                -D OPENVOCS_ROOT='"$(ROOT)"' \
                -D OV_VERSION='"fuzz"' -D OV_VERSION_BUILD_ID='"0"' \
                -D OV_VERSION_COMMIT_ID='"0"' -D OV_VERSION_BUILD_DATE='"0"' \
                -D OV_VERSION_COMPILER='"$(FUZZ_CC)"' \
                -D OV_PLUGINS_INSTALLDIR='"/usr/lib/openvocs/plugins"' \
                -D OV_TEST_RESOURCE_DIR='"$(ROOT)/build/test/ov_format/resources/"'

# ov_format_crypt: a key derivation for each input, a cheap one here. Such a
# build is refused without the mark, which clang sets for libFuzzer itself.
DEFINITIONS  += -D FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION \
                -D OV_FORMAT_CRYPT_KDF_ITERATIONS=1

PKG_CFLAGS   := $(shell pkg-config --cflags openssl 2>/dev/null)
PKG_LIBS     := $(shell pkg-config --libs openssl 2>/dev/null)
ifeq ($(strip $(PKG_LIBS)),)
PKG_LIBS     := -lcrypto
endif

# -fno-sanitize-recover: undefined behaviour stops the fuzzer like an error
#  of the address sanitizer does
FLAGS        := -std=c11 -g -O1 -fno-omit-frame-pointer -w \
                $(SAN_COMPILE) -fno-sanitize-recover=undefined \
                $(PKG_CFLAGS) \
                -I$(ROOT)/build -I$(ROOT)/build/include -I$(SHARED) $(DEFINITIONS)

LINK_LIBS    := $(PKG_LIBS) $(if $(filter Linux,$(UNAME)),-lsystemd) -lm -pthread -ldl

BINARIES     := $(addprefix $(BIN)/fuzz_,$(TARGETS))

# Keep the objects of the libraries: they are intermediate files to make
.SECONDARY:

.PHONY: all run replay clean check_headers $(addprefix run-,$(TARGETS)) \
        $(addprefix replay-,$(TARGETS))

all: check_headers $(BINARIES)

# The sources include the headers of other libraries from build/include,
# which the build of the libraries creates
check_headers:
	@test -e $(ROOT)/build/include/ov_log/ov_log.h || \
		(echo "build/include is missing: build the libraries first (make in $(ROOT))"; false)

$(OBJ)/lib/%.o: $(ROOT)/src/lib/%.c
	@mkdir -p $(dir $@)
	@echo "[CC     ] $(notdir $<)"
	@cd $(ROOT)/src/lib/$(firstword $(subst /, ,$*)) && \
		$(FUZZ_CC) $(FLAGS) -MMD -MP -Iinclude -c $< -o $@

$(OBJ)/standalone.o: $(SHARED)/standalone.c
	@mkdir -p $(dir $@)
	@$(FUZZ_CC) $(FLAGS) -MMD -MP -c $< -o $@

$(OBJ)/%.o: $(HERE)/%.c $(HERE)/fuzz_format.h $(SHARED)/fuzz.h
	@mkdir -p $(dir $@)
	@echo "[CC     ] $(notdir $<)"
	@$(FUZZ_CC) $(FLAGS) -MMD -MP -c $< -o $@

$(BIN)/fuzz_%: $(OBJ)/fuzz_%.o $(DRIVER) $(LIB_OBJECTS)
	@mkdir -p $(dir $@)
	@$(FUZZ_CC) $(SAN_LINK) -o $@ $^ $(LINK_LIBS)
	@echo "[FUZZER ] $(notdir $@) created"

# -----------------------------------------------------------------------------

run: $(addprefix run-,$(TARGETS))

replay: $(addprefix replay-,$(TARGETS))

smoke: $(addprefix smoke-,$(TARGETS))

FUZZ_MUTATE  ?= 2000

ifeq ($(FUZZ_ENGINE), libfuzzer)

$(addprefix run-,$(TARGETS)): run-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$* $(OUT)/findings/$*
	@echo "[FUZZ   ] $* for $(FUZZ_SECONDS) s"
	@cd $(OUT)/findings/$* && $(BIN)/fuzz_$* \
		-max_total_time=$(FUZZ_SECONDS) -max_len=$(FUZZ_MAX_LEN) \
		-timeout=10 -rss_limit_mb=2048 -print_final_stats=1 \
		$(if $(wildcard $(HERE)/dict/$*.dict),-dict=$(HERE)/dict/$*.dict) \
		$(if $(filter-out 1,$(FUZZ_JOBS)),-jobs=$(FUZZ_JOBS) -workers=$(FUZZ_JOBS)) \
		$(CORPUS)/$* $(HERE)/seeds/$*

$(addprefix replay-,$(TARGETS)): replay-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$* $(OUT)/findings/$* $(OUT)/logs
	@cd $(OUT)/findings/$* && log="$(OUT)/logs/$*.replay.log" && \
		if $(BIN)/fuzz_$* -runs=0 -timeout=10 $(CORPUS)/$* $(HERE)/seeds/$* > "$$log" 2>&1; then \
			tail -1 "$$log"; \
		else \
			rc=$$?; tail -n 40 "$$log"; exit $$rc; \
		fi

$(addprefix smoke-,$(TARGETS)): smoke-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$* $(OUT)/findings/$* $(OUT)/logs
	@cd $(OUT)/findings/$* && log="$(OUT)/logs/$*.smoke.log" && \
		if $(BIN)/fuzz_$* -runs=$(FUZZ_MUTATE) -max_len=$(FUZZ_MAX_LEN) -timeout=10 $(CORPUS)/$* $(HERE)/seeds/$* > "$$log" 2>&1; then \
			tail -1 "$$log"; \
		else \
			rc=$$?; tail -n 40 "$$log"; exit $$rc; \
		fi

else

$(addprefix run-,$(TARGETS)): run-%:
	@echo "run needs FUZZ_ENGINE=libfuzzer"; false

$(addprefix replay-,$(TARGETS)): replay-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$*
	@find $(HERE)/seeds/$* $(CORPUS)/$* -type f -print0 | FUZZ_MUTATE=0 xargs -0 $(BIN)/fuzz_$*

$(addprefix smoke-,$(TARGETS)): smoke-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$*
	@find $(HERE)/seeds/$* $(CORPUS)/$* -type f -print0 | FUZZ_MUTATE=$(FUZZ_MUTATE) xargs -0 $(BIN)/fuzz_$*

endif

# an object is built again if one of the files it includes was changed
-include $(shell find $(OBJ) -name '*.d' 2>/dev/null)

clean:
	rm -rf $(OUT)
