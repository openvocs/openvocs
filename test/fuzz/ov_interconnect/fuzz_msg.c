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

#include <ov_interconnect/ov_interconnect_msg.h>
#include <ov_value/ov_value.h>

#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size == 0 || size > 4096)
        return 0;

    /* Split input into NUL-terminated fields to fuzz message builders */
    char buf[4097] = {0};
    memcpy(buf, data, size);
    buf[size] = '\0';

    const char *s1 = buf;
    const char *s2 = (size > 1) ? buf + (size / 4) : "";
    const char *s3 = (size > 2) ? buf + (size / 2) : "";
    const char *s4 = (size > 3) ? buf + ((3 * size) / 4) : NULL;
    uint32_t port = (uint32_t)data[0] | ((size > 1 ? (uint32_t)data[1] : 0) << 8);

    ov_value *m1 = ov_interconnect_msg_register(s1, s2);
    m1 = ov_value_free(m1);

    ov_value *m2 = ov_interconnect_msg_connect_media(s1, s2, s3, port, s4);
    m2 = ov_value_free(m2);

    ov_value *m3 = ov_interconnect_msg_connect_loops();
    m3 = ov_value_free(m3);

    return 0;
}
