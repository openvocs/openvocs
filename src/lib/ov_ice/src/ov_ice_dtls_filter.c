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
        @file           ov_ice_dtls_filter.c
        @author         Markus

        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_dtls_filter.h"

#include <errno.h>
#include <ov_encryption/ov_dtls.h>

static int dtls_bio_write(BIO *bio, const char *in, int size) {

    if (size <= 0 || !bio || !in)
        return -1;

    ov_ice_pair *pair = ov_ice_pair_cast(BIO_get_data(bio));
    if (!pair)
        return -1;

    /* The error of the send itself decides whether the write is to be
     * repeated. ov_ice_pair_send fails without a system call as well (no
     * candidate, no address): errno is cleared before, so the errno of
     * whatever was called earlier (EAGAIN of the last read of the event
     * loop) is not taken for it. */

    errno = 0;
    int result = (int)ov_ice_pair_send(pair, (const uint8_t *)in, (size_t)size);
    int error = (result < 0) ? errno : 0;

    return ov_dtls_bio_write_result_error(bio, result, error);
}

static ov_dtls_bio_filter g_ice_dtls_filter =
    OV_DTLS_BIO_FILTER_INIT("ICE DTLS writer", dtls_bio_write);

bool ov_ice_dtls_filter_init(void) {
    return ov_dtls_bio_filter_init(&g_ice_dtls_filter);
}

void ov_ice_dtls_filter_deinit(void) {
    ov_dtls_bio_filter_deinit(&g_ice_dtls_filter);
}

BIO *ov_ice_dtls_filter_pair_bio_create(ov_ice_pair *pair) {
    return ov_dtls_bio_filter_create_bio(&g_ice_dtls_filter, pair);
}
