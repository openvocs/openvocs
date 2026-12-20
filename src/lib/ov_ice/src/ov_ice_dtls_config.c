/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_dtls_config.c
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_dtls_config.h"

#include <ov_encryption/ov_dtls.h>
#include <string.h>

_Static_assert(OV_ICE_SRTP_PROFILE_MAX == OV_DTLS_PROFILE_MAX,
               "SRTP profile buffer sizes must match");

/*----------------------------------------------------------------------------*/

ov_ice_dtls_config ov_ice_dtls_config_from_value(const ov_value *input) {

    ov_ice_dtls_config out = {0};

    const ov_value *conf = ov_value_object_get(input, OV_ICE_SSL_KEY);
    if (!conf)
        conf = input;

    ov_dtls_config parsed = {0};
    if (!ov_dtls_config_parse_object(conf, OV_ICE_SSL_KEY_DTLS,
                                     OV_ICE_DTLS_SRTP_PROFILES, false, &parsed))
        return out;

    memcpy(out.cert, parsed.cert, sizeof(out.cert));
    memcpy(out.key, parsed.key, sizeof(out.key));
    memcpy(out.ca.file, parsed.ca.file, sizeof(out.ca.file));
    memcpy(out.ca.path, parsed.ca.path, sizeof(out.ca.path));
    memcpy(out.srtp.profile, parsed.srtp.profile, sizeof(out.srtp.profile));
    out.dtls.keys.quantity = parsed.dtls.keys.quantity;
    out.dtls.keys.length = parsed.dtls.keys.length;
    out.dtls.keys.lifetime_usec = parsed.dtls.keys.lifetime_usec;

    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_dtls_config_init(ov_ice_dtls_config *c) {

    if (!c)
        goto error;

    if (0 == c->cert[0]) {

        ov_log_error("DTLS config without certificate");
        goto error;
    }

    if (0 == c->key[0]) {

        ov_log_error("DTLS config without key");
        goto error;
    }

    if (0 == c->srtp.profile[0])
        snprintf(c->srtp.profile, OV_ICE_SRTP_PROFILE_MAX, "%s",
                 OV_ICE_DTLS_SRTP_PROFILES);

    if (0 == c->reconnect_interval_usec)
        c->reconnect_interval_usec = OV_ICE_DTLS_RECONNECT_INTERVAL_USEC;

    if (0 == c->dtls.keys.lifetime_usec)
        c->dtls.keys.lifetime_usec = OV_ICE_DTLS_KEY_LIFETIME_USEC;

    if (0 == c->dtls.keys.quantity)
        c->dtls.keys.quantity = OV_ICE_DTLS_KEY_QUANTITY;

    if (0 == c->dtls.keys.length)
        c->dtls.keys.length = OV_ICE_DTLS_KEY_LENGTH;

    return true;

error:
    return false;
}
