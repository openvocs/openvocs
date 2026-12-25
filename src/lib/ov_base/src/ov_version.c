/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
*/
#include "../include/ov_version.h"
#include <string.h>

/* No inline functions of the header: a module got the version it was built with
 * or the one of the library, as the compiler liked. */
const char *ov_version(void) { return OV_VERSION; }
const char *ov_version_build_id(void) { return OV_VERSION_BUILD_ID; }
const char *ov_version_build_date(void) { return OV_VERSION_BUILD_DATE; }
/*----------------------------------------------------------------------------*/
static char g_additional_info[1000] = {0};
/*----------------------------------------------------------------------------*/
char const *ov_version_additional_info(void) { return g_additional_info; }
/*----------------------------------------------------------------------------*/
bool ov_version_set_additional_info(char const *additional_info) {

    if (0 == additional_info) {
        return false;
    } else {
        size_t str_length = strnlen(additional_info, sizeof(g_additional_info));
        if (str_length > sizeof(g_additional_info) - 1) {
            return false;
        } else {
            memcpy(g_additional_info, additional_info, str_length + 1);
            return true;
        }
    }
}
/*----------------------------------------------------------------------------*/
