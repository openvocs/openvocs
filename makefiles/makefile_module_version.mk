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
#       Shared version derivation for external openvocs modules.
#       Each module keeps its own makefiles/makefile_version.mk declaring:
#
#         OV_PRO_EDITION       := 1
#         OV_PRO_VERSION_MAJOR := 1
#         OV_PRO_VERSION_MINOR := 0
#         OV_PRO_VERSION_PATCH := 0
#         OV_VER_PREFIX        := OV_PRO
#         OV_VER_ROOT          := $(OV_PRO_ROOT)
#         include $(OPENVOCS_ROOT)/makefiles/makefile_module_version.mk
#
#       Uses OV_VER_* (not OV_MOD_*) so including a second module's version file
#       (e.g. pbx including sip_gateway/makefiles/makefile_version.mk) never
#       overwrites the active module's OV_MOD_PREFIX.

#
#       <prefix>_COMMUNITY and <prefix>_COMMUNITY_NEXT are the bounds of the
#       package openvocs-common a package of the module requires (>= and <<, in
#       its control and spec):
#
#       - in a line with long term support (abi/lts_lines) the whole line: built
#         with X.Y.3 it requires >= X.Y.0, << X.(Y+1). It is built once for
#         the line, whatever patch release is installed, before or after.
#         This is safe only as a patch release of such a line neither changes
#         nor adds anything a module can use: each one is compared with the
#         baseline of X.Y.0, and fails the pipeline and the tag else
#         (scripts/check_abi.sh, scripts/release_tag.sh).
#       - the patch it was built with in other lines (4.6.11: >= 4.6.11,
#         << 4.6.12): there is no baseline, nothing tells that the ABI is the
#         same.
#
#       The packages openvocs-* of one build require each other by the exact
#       version and release: they are made and updated together.

_OV_VER_COMMUNITY_MK := $(firstword $(wildcard \
    $(OPENVOCS_ROOT)/makefiles/makefile_version.mk \
    $(OV_VER_ROOT)/community/makefiles/makefile_version.mk))

define _OV_DEFINE_MODULE_VERSION
$(1)_VERSION            := $$($(1)_VERSION_MAJOR).$$($(1)_VERSION_MINOR).$$($(1)_VERSION_PATCH)
$(1)_VERSION_HEX        := $$(shell printf "%02i%02i%02i\n" $$($(1)_VERSION_MAJOR) $$($(1)_VERSION_MINOR) $$($(1)_VERSION_PATCH))
$(1)_VERSION_BUILD_ID   := $$(shell git -C "$(OV_VER_ROOT)" rev-list --count HEAD 2>/dev/null || echo 0)
$(1)_SOURCE_DATE_EPOCH  := $$(or $$(SOURCE_DATE_EPOCH),$$(shell git -C "$(OV_VER_ROOT)" log -1 --format=%ct 2>/dev/null),$$(shell date +%s))
$(1)_VERSION_BUILD_DATE := $$(shell date -u -d @$$($(1)_SOURCE_DATE_EPOCH) '+%Y.%m.%d_%H:%M:%S' 2>/dev/null || date -u -r $$($(1)_SOURCE_DATE_EPOCH) '+%Y.%m.%d_%H:%M:%S')
$(1)_VERSION_COMPILER   := $$(shell echo $$(CC) && $$(CC) -dumpversion 2>/dev/null)
$(1)_VERSION_COMMIT_ID  := $$(shell git -C "$(OV_VER_ROOT)" log --format="%H" -n 1 2>/dev/null || echo unknown)
ifneq (,$(_OV_VER_COMMUNITY_MK))
_OV_VER_BOUNDS          := $$(shell V=$$$$(awk '/^OV_VERSION_(MAJOR|MINOR|PATCH) / { v = v s $$$$3; s = "." } END { print v }' "$(_OV_VER_COMMUNITY_MK)"); \
                               bash "$(dir $(_OV_VER_COMMUNITY_MK))../scripts/lts_line.sh" "$$$$V" 2>/dev/null && LTS=1; \
                               echo "$$$$V" | awk -F. -v lts="$$$$LTS" '{ if (lts) print $$$$1 "." $$$$2 ".0", $$$$1 "." ($$$$2 + 1); else print $$$$0, $$$$1 "." $$$$2 "." ($$$$3 + 1) }')
$(1)_COMMUNITY          := $$(word 1,$$(_OV_VER_BOUNDS))
$(1)_COMMUNITY_NEXT     := $$(word 2,$$(_OV_VER_BOUNDS))
endif
endef

$(eval $(call _OV_DEFINE_MODULE_VERSION,$(OV_VER_PREFIX)))
