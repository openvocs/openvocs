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
        @file           ov_ice_proxy_generic_dtls_config.c
        @author         Markus Töpfer

        @date           2024-05-04


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_proxy_generic_dtls_config.h"

#include <ov_encryption/ov_dtls.h>
#include <string.h>

_Static_assert(OV_ICE_PROXY_SRTP_PROFILE_MAX == OV_DTLS_PROFILE_MAX,
               "SRTP profile buffer sizes must match");

ov_ice_proxy_generic_dtls_config
ov_ice_proxy_generic_dtls_config_from_value(const ov_value *input) {

    ov_ice_proxy_generic_dtls_config out = {0};

    const ov_value *conf = ov_value_object_get(input, OV_ICE_PROXY_SSL_KEY);
    if (!conf)
        conf = input;

    ov_dtls_config parsed = {0};
    if (!ov_dtls_config_parse_object(conf, OV_ICE_PROXY_SSL_KEY_DTLS,
                                     ov_ice_proxy_generic_dtls_SRTP_PROFILES,
                                     false, &parsed))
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
