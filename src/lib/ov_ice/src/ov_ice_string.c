/***
        ------------------------------------------------------------------------

        Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. http://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_ice_string.c
        @author         Markus Toepfer

        @date           2018-05-28

        @ingroup        ov_ice

        @brief          Implementation ov_ice sdp grammar.


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_string.h"

#include <ov_base/ov_random.h>
#include <ov_sdp/ov_sdp_grammar.h>
#include <ov_base/ov_time.h>

bool ov_ice_string_fill_random(char *buffer, size_t length) {

    /* Used for ice-ufrag and ice-pwd, which MUST be chosen randomly
     * (RFC 8445, 5.3) and authenticate the connectivity checks.
     *
     * This used to reseed random() with the current time in microseconds on
     * every call: two calls within the same microsecond returned the same
     * string, and strings were predictable from the time. */

    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                   "abcdefghijklmnopqrstuvwxyz"
                                   "0123456789+/";

    if (!buffer || length < 1)
        return false;

    uint8_t random[64] = {0};
    size_t done = 0;

    while (done < length) {

        size_t chunk = length - done;
        if (chunk > sizeof(random))
            chunk = sizeof(random);

        if (!ov_random_bytes_with_zeros(random, chunk))
            return false;

        // 64 ice-chars, 6 bit of each byte: uniform
        for (size_t i = 0; i < chunk; i++)
            buffer[done + i] = alphabet[random[i] & 0x3F];

        done += chunk;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                               GRAMMAR
 *
 *      ------------------------------------------------------------------------
 *
 */

bool ov_ice_string_is_ice_char(const char *start, size_t length) {

    if (!start || length == 0)
        return false;

    for (size_t i = 0; i < length; i++) {

        unsigned char c = (unsigned char)start[i];
        bool is_alnum = ((c >= '0') && (c <= '9')) ||
                        ((c >= 'A') && (c <= 'Z')) ||
                        ((c >= 'a') && (c <= 'z'));
        if (!is_alnum && (c != '+') && (c != '/'))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_foundation(const char *start, size_t length) {

    if (!start || length == 0 || length > 32)
        return false;

    return ov_ice_string_is_ice_char(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_component_id(const char *start, size_t length) {

    if (!start || length == 0 || length > 5)
        return false;

    for (size_t i = 0; i < length; i++) {

        unsigned char c = (unsigned char)start[i];
        if ((c < '0') || (c > '9'))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_transport(const char *start, size_t length) {

    return ov_ice_string_is_token(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_transport_extension(const char *start, size_t length) {

    return ov_sdp_is_token(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_priority(const char *start, size_t length) {

    if (!start || length == 0 || length > 10)
        return false;

    for (size_t i = 0; i < length; i++) {

        unsigned char c = (unsigned char)start[i];
        if ((c < '0') || (c > '9'))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_candidate_type(const char *start, size_t length) {

    if (!start || length < 5)
        return false;

    if (0 != strncmp(start, "typ ", 4))
        return false;

    return ov_sdp_is_token(start + 4, length - 4);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_host(const char *start, size_t length) {

    if (!start || length != 4)
        return false;

    if (0 == strncmp(start, "host", 4))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_srflx(const char *start, size_t length) {

    if (!start || length != 5)
        return false;

    if (0 == strncmp(start, "srflx", 5))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_prflx(const char *start, size_t length) {

    if (!start || length != 5)
        return false;

    if (0 == strncmp(start, "prflx", 5))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_relay(const char *start, size_t length) {

    if (!start || length != 5)
        return false;

    if (0 == strncmp(start, "relay", 5))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_token(const char *start, size_t length) {

    return ov_sdp_is_token(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_connection_address(const char *start, size_t length) {

    return ov_sdp_is_address(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_connection_port(const char *start, size_t length) {

    /* The digits of the `length` characters given, nothing else: the
     * string is not terminated (strtoll read on behind it, and took sign
     * and spaces as part of a port). */

    if (!start || length == 0 || length > 5)
        return false;

    uint32_t number = 0;

    for (size_t i = 0; i < length; i++) {

        if ((start[i] < '0') || (start[i] > '9'))
            return false;

        number = number * 10 + (uint32_t)(start[i] - '0');
    }

    if ((number < 1) || (number > 65535))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_related_address(const char *start, size_t length) {

    if (!start || length < 7)
        return false;

    if (0 != strncmp(start, "raddr ", 6))
        return false;

    return ov_ice_string_is_connection_address(start + 6, length - 6);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_related_port(const char *start, size_t length) {

    if (!start || length < 7)
        return false;

    if (0 != strncmp(start, "rport ", 6))
        return false;

    return ov_ice_string_is_connection_port(start + 6, length - 6);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_extension_name(const char *start, size_t length) {

    return ov_sdp_is_byte_string(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_extension_value(const char *start, size_t length) {

    return ov_sdp_is_byte_string(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_lite_key(const char *start, size_t length) {

    if (!start || length != 8)
        return false;

    if (0 == strncmp("ice-lite", start, length))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_mismatch_key(const char *start, size_t length) {

    if (!start || length != 12)
        return false;

    if (0 == strncmp("ice-mismatch", start, length))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_pwd_key(const char *start, size_t length) {

    if (!start || length != 7)
        return false;

    if (0 == strncmp("ice-pwd", start, length))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_ufrag_key(const char *start, size_t length) {

    if (!start || length != 9)
        return false;

    if (0 == strncmp("ice-ufrag", start, length))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_options_key(const char *start, size_t length) {

    if (!start || length != 11)
        return false;

    if (0 == strncmp("ice-options", start, length))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_has_option(const char *options, const char *option) {

    if (!options || !option || (0 == option[0]))
        return false;

    const size_t length = strlen(option);

    while (0 != *options) {

        options += strspn(options, " ");
        size_t token = strcspn(options, " ");

        if ((token == length) && (0 == memcmp(options, option, length)))
            return true;

        options += token;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_pwd(const char *start, size_t length) {

    if (!start || length < 22 || length > 256)
        return false;

    return ov_ice_string_is_ice_char(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_ufrag(const char *start, size_t length) {

    if (!start || length < 4 || length > 256)
        return false;

    return ov_ice_string_is_ice_char(start, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_string_is_ice_option_tag(const char *start, size_t length) {

    if (!start || length == 0)
        return false;

    return ov_ice_string_is_ice_char(start, length);
}