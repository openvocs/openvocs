/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_app_test_plugin_v4.c
        @author         Markus Töpfer
        @date           2026-12-22

        ov_app_test_plugin.c, built with the header of version 4 of the plugins.

        ------------------------------------------------------------------------
*/
// (the header of today has the same guard)
#include "ov_app_plugin_v4.h"

#define TEST_PLUGIN_NAME "ov_app_test_plugin_v4"
#include "ov_app_test_plugin.c"

_Static_assert(4 == OV_APP_PLUGIN_VERSION, "built with the header of today");
