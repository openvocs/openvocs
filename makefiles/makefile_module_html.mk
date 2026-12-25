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
#       Shared `html` target for modules providing ov_cc web UI modules under
#       src/HTML/ (see src/service/ov_cc/MODULES.md).

OV_CC_COMMUNITY    ?= $(OPENVOCS_ROOT)
OV_CC_SERVICE       = $(OV_CC_COMMUNITY)/src/service/ov_cc
_OV_HTML_QUIET      = $(if $(OV_MOD_ACTIVE_PREFIX),$($(OV_MOD_ACTIVE_PREFIX)_QUIET),@)

.PHONY: html
html:
	@test -f $(OV_CC_SERVICE)/scripts/ov_cc_modules.sh || \
		{ echo "$(OV_CC_COMMUNITY) has no page with modules, use another one: make html OV_CC_COMMUNITY=<directory>"; exit 1; }
	$(_OV_HTML_QUIET)cp -R src/HTML/. $(OV_CC_SERVICE)/HTML/
	$(_OV_HTML_QUIET)sh $(OV_CC_SERVICE)/scripts/ov_cc_modules.sh $(OV_CC_SERVICE)/HTML
	@echo "[HTML   ] copied to $(OV_CC_SERVICE)/HTML"
