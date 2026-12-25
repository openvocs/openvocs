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
ROOT         := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../..)
HERE         := $(ROOT)/test/fuzz/ov_http
SHARED       := $(ROOT)/test/fuzz/ov_base

UNAME        := $(shell uname)
FUZZ_CC      ?= clang
ifndef FUZZ_ENGINE
HAVE_LIBFUZZER := $(shell printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long s){(void)d;(void)s;return 0;}\n' | $(FUZZ_CC) -x c -fsanitize=fuzzer - -o /dev/null 2>/dev/null && echo yes)
FUZZ_ENGINE  := $(if $(HAVE_LIBFUZZER),libfuzzer,standalone)
endif
FUZZ_SECONDS ?= 60
FUZZ_JOBS    ?= 1
FUZZ_MAX_LEN ?= 8192

# fuzz_pointer streams inputs of up to 64 KiB (FUZZ_STREAM_MAX) through the
# parser and compares them to the parse at once: with the default length and
# len_control (which grows inputs slowly) the long streams were never made
FUZZ_MAX_LEN_pointer ?= 65536
FUZZ_ARGS_pointer    ?= -len_control=0
fuzz_max_len = $(or $(FUZZ_MAX_LEN_$(1)),$(FUZZ_MAX_LEN))

TARGETS      := http pointer websocket imf

OUT          := $(ROOT)/build/fuzz/ov_http/$(FUZZ_ENGINE)
OBJ          := $(OUT)/obj
BIN          := $(OUT)/bin
CORPUS       := $(ROOT)/build/fuzz/ov_http/corpus

ifeq ($(FUZZ_ENGINE), libfuzzer)
SAN_COMPILE  := -fsanitize=fuzzer-no-link,address,undefined
SAN_LINK     := -fsanitize=fuzzer,address,undefined
DRIVER       :=
else
SAN_COMPILE  := -fsanitize=address,undefined
SAN_LINK     := -fsanitize=address,undefined
DRIVER       := $(OBJ)/standalone.o
endif

LIBS         := ov_arch ov_log ov_base ov_value ov_net ov_encryption ov_http

LIB_SOURCES  := $(foreach lib,$(LIBS),\
                $(filter-out %_test.c %_test_fixture.c %_test_interface.c,$(shell find $(ROOT)/src/lib/$(lib) -name '*.c' ! -path '*/test_plugin/*')))
LIB_OBJECTS  := $(patsubst $(ROOT)/src/lib/%.c,$(OBJ)/lib/%.o,$(LIB_SOURCES))

PKG_CFLAGS   := $(shell pkg-config --cflags openssl libsrtp2 2>/dev/null)
PKG_LIBS     := $(shell pkg-config --libs openssl libsrtp2 2>/dev/null)

DEFINITIONS  := -D _DEFAULT_SOURCE -D _POSIX_C_SOURCE=200809 -D _XOPEN_SOURCE=500 \
                $(if $(filter Darwin,$(UNAME)),-D _DARWIN_C_SOURCE=__DARWIN_C_FULL) \
                -D OPENVOCS_ROOT='"$(ROOT)"' \
                -D OV_VERSION='"fuzz"' -D OV_VERSION_BUILD_ID='"0"' \
                -D OV_VERSION_COMMIT_ID='"0"' -D OV_VERSION_BUILD_DATE='"0"' \
                -D OV_VERSION_COMPILER='"$(FUZZ_CC)"'

FLAGS        := -std=c11 -g -O1 -fno-omit-frame-pointer -w \
                $(SAN_COMPILE) -fno-sanitize-recover=undefined \
                $(PKG_CFLAGS) \
                -I$(ROOT)/build -I$(ROOT)/build/include -I$(SHARED) $(DEFINITIONS)

LINK_LIBS    := $(PKG_LIBS) -lm $(if $(filter Linux,$(UNAME)),-lsystemd) -pthread
BINARIES     := $(addprefix $(BIN)/fuzz_,$(TARGETS))

.SECONDARY:
.PHONY: all run replay smoke clean check_headers $(addprefix run-,$(TARGETS)) \
        $(addprefix replay-,$(TARGETS)) $(addprefix smoke-,$(TARGETS))

all: check_headers $(BINARIES)

check_headers:
	@test -e $(ROOT)/build/include/ov_http/ov_http_pointer.h || \
		(echo "build/include is missing: build the libraries first (make in $(ROOT))"; false)

$(OBJ)/lib/%.o: $(ROOT)/src/lib/%.c
	@mkdir -p $(dir $@)
	@echo "[CC     ] $(notdir $<)"
	@cd $(ROOT)/src/lib/$(firstword $(subst /, ,$*)) && \
		$(FUZZ_CC) $(FLAGS) -MMD -MP -Iinclude -c $< -o $@

$(OBJ)/standalone.o: $(SHARED)/standalone.c $(SHARED)/fuzz.h
	@mkdir -p $(dir $@)
	@echo "[CC     ] standalone.c"
	@$(FUZZ_CC) $(FLAGS) -MMD -MP -c $< -o $@

$(OBJ)/%.o: $(HERE)/%.c $(SHARED)/fuzz.h
	@mkdir -p $(dir $@)
	@echo "[CC     ] $(notdir $<)"
	@$(FUZZ_CC) $(FLAGS) -MMD -MP -c $< -o $@

$(BIN)/fuzz_%: $(OBJ)/fuzz_%.o $(DRIVER) $(LIB_OBJECTS)
	@mkdir -p $(dir $@)
	@$(FUZZ_CC) $(SAN_LINK) -o $@ $^ $(LINK_LIBS)
	@echo "[FUZZER ] $(notdir $@) created"

run: $(addprefix run-,$(TARGETS))
replay: $(addprefix replay-,$(TARGETS))
smoke: $(addprefix smoke-,$(TARGETS))

FUZZ_MUTATE  ?= 2000

ifeq ($(FUZZ_ENGINE), libfuzzer)
$(addprefix run-,$(TARGETS)): run-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$* $(OUT)/findings/$*
	@echo "[FUZZ   ] $* for $(FUZZ_SECONDS) s"
	@cd $(OUT)/findings/$* && $(BIN)/fuzz_$* \
		-max_total_time=$(FUZZ_SECONDS) -max_len=$(call fuzz_max_len,$*) \
		$(FUZZ_ARGS_$*) \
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
		if $(BIN)/fuzz_$* -runs=$(FUZZ_MUTATE) -max_len=$(call fuzz_max_len,$*) $(FUZZ_ARGS_$*) -timeout=10 $(CORPUS)/$* $(HERE)/seeds/$* > "$$log" 2>&1; then \
			tail -1 "$$log"; \
		else \
			rc=$$?; tail -n 40 "$$log"; exit $$rc; \
		fi
else
$(addprefix run-,$(TARGETS)): run-%:
	@echo "run needs FUZZ_ENGINE=libfuzzer"; false

$(addprefix replay-,$(TARGETS)): replay-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$*
	@find $(HERE)/seeds/$* $(CORPUS)/$* -type f -print0 | xargs -0 $(BIN)/fuzz_$*

$(addprefix smoke-,$(TARGETS)): smoke-%: check_headers $(BIN)/fuzz_%
	@mkdir -p $(CORPUS)/$*
	@find $(HERE)/seeds/$* $(CORPUS)/$* -type f -print0 | FUZZ_MUTATE=$(FUZZ_MUTATE) xargs -0 $(BIN)/fuzz_$*
endif

# an object is built again if one of the files it includes was changed
-include $(shell find $(OBJ) -name '*.d' 2>/dev/null)

clean:
	@rm -rf $(OUT)
