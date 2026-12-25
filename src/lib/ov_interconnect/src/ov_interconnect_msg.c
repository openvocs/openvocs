/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_interconnect_msg.c
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#include "../include/ov_interconnect_msg.h"

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_value/ov_value_api.h>

#include <math.h>
#include <openssl/crypto.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

bool ov_interconnect_msg_set_capabilities(ov_value *object) {

    if (!object)
        return false;

    ov_value *version = ov_value_number(OV_INTERCONNECT_MSG_PROTOCOL);

    if (!ov_value_object_set(object, OV_INTERCONNECT_MSG_VERSION, version)) {
        ov_value_free(version);
        return false;
    }

    ov_value *list = ov_value_array();
    ov_value *item =
        ov_value_string(OV_INTERCONNECT_CAPABILITY_SIGNED_KEEPALIVE);

    if (!ov_value_array_push(list, item)) {
        ov_value_free(item);
        ov_value_free(list);
        return false;
    }

    if (!ov_value_object_set(object, OV_INTERCONNECT_MSG_CAPABILITIES, list)) {
        ov_value_free(list);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_interconnect_msg_get_version(const ov_value *object) {

    const ov_value *value =
        ov_value_object_get(object, OV_INTERCONNECT_MSG_VERSION);

    if (!ov_value_is_number(value))
        return 1;

    const double version = ov_value_get_number(value);

    if (!isfinite(version) || (version < 1) || (version > UINT32_MAX) ||
        (floor(version) != version))
        return 1;

    return (uint32_t)version;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_msg_has_capability(const ov_value *object,
                                        const char *capability) {

    const ov_value *list =
        ov_value_object_get(object, OV_INTERCONNECT_MSG_CAPABILITIES);

    if (!capability || !ov_value_is_array(list))
        return false;

    const size_t count = ov_value_array_count(list);

    for (size_t i = 0; i < count; i++) {

        const char *item = ov_value_get_string(ov_value_array_get(list, i));

        if (item && (0 == strcmp(item, capability)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_interconnect_msg_register(const char *name,
                                            const char *pass) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!name || !pass)
        goto error;

    out = ov_value_api_message_create("register", NULL, 0);
    par = ov_value_api_set_parameter(out);

    val = ov_value_string(name);

    if (!ov_value_object_set(par, "name", val))
        goto error;

    val = ov_value_string(pass);
    if (!ov_value_object_set(par, "password", val))
        goto error;

    return out;

error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_interconnect_msg_connect_media(const char *name,
                                                 const char *codec,
                                                 const char *host,
                                                 uint32_t port,
                                                 const char *fingerprint) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!name || !codec || !host || !port || (port > UINT16_MAX))
        goto error;

    out = ov_value_api_message_create("connect_media", NULL, 0);
    par = ov_value_api_set_parameter(out);

    val = ov_value_string(name);

    if (!ov_value_object_set(par, "name", val))
        goto error;

    val = ov_value_string(codec);
    if (!ov_value_object_set(par, "codec", val))
        goto error;

    val = ov_value_string(host);
    if (!ov_value_object_set(par, "host", val))
        goto error;

    val = ov_value_number(port);
    if (!ov_value_object_set(par, "port", val))
        goto error;

    val = NULL;

    if (fingerprint) {

        val = ov_value_string(fingerprint);
        if (!ov_value_object_set(par, "fingerprint", val))
            goto error;

        val = NULL;
    }

    return out;

error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

#define KEEPALIVE_KEY_PART_MAX 64

bool ov_interconnect_msg_set_keepalive_key(ov_value *object,
                                           const uint8_t *part, size_t size) {

    static const char digits[] = "0123456789abcdef";

    char hex[2 * KEEPALIVE_KEY_PART_MAX + 1] = {0};

    if (!object || !part || (0 == size) || (size > KEEPALIVE_KEY_PART_MAX))
        return false;

    for (size_t i = 0; i < size; i++) {
        hex[2 * i] = digits[part[i] >> 4];
        hex[2 * i + 1] = digits[part[i] & 0x0f];
    }

    ov_value *val = ov_value_string(hex);
    OPENSSL_cleanse(hex, sizeof(hex));

    if (!ov_value_object_set(object, OV_INTERCONNECT_MSG_KEEPALIVE_KEY, val)) {
        ov_value_free(val);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static int hex_digit(char c) {

    if ((c >= '0') && (c <= '9'))
        return c - '0';
    if ((c >= 'a') && (c <= 'f'))
        return c - 'a' + 10;
    if ((c >= 'A') && (c <= 'F'))
        return c - 'A' + 10;

    return -1;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_msg_get_keepalive_key(const ov_value *object,
                                           uint8_t *part, size_t size) {

    if (!object || !part || (0 == size))
        return false;

    const char *hex = ov_value_get_string(
        ov_value_object_get(object, OV_INTERCONNECT_MSG_KEEPALIVE_KEY));

    if (!hex || (strlen(hex) != 2 * size))
        return false;

    for (size_t i = 0; i < size; i++) {

        int high = hex_digit(hex[2 * i]);
        int low = hex_digit(hex[2 * i + 1]);

        if ((high < 0) || (low < 0)) {
            OPENSSL_cleanse(part, size);
            return false;
        }

        part[i] = (uint8_t)((high << 4) | low);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_interconnect_msg_connect_loops(void) {

    ov_value *out = NULL;

    out = ov_value_api_message_create("connect_loops", NULL, 0);

    return out;
}
