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
*/
#include "fuzz.h"

#include <ov_core/ov_core.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    ov_value *json = ov_value_json_parse((const char *)data, size,
                                         ov_value_config_default(), NULL);
    if (!json) return 0;

    ov_core_config config = ov_core_config_from_value(json);

    // each string ends within its array
    FUZZ_CHECK(memchr(config.path, 0, sizeof(config.path)));
    FUZZ_CHECK(memchr(config.socket.host, 0, sizeof(config.socket.host)));
    FUZZ_CHECK(memchr(config.ssl.certificate.cert, 0,
                      sizeof(config.ssl.certificate.cert)));
    FUZZ_CHECK(memchr(config.ldap.config.host, 0,
                      sizeof(config.ldap.config.host)));
    FUZZ_CHECK(memchr(config.ldap.config.pass, 0,
                      sizeof(config.ldap.config.pass)));

    ov_value_free(json);
    return 0;
}
