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
        @file           ov_interconnect_dtls_filter.c
        @author         Töpfer, Markus

        ------------------------------------------------------------------------
*/
#include "../include/ov_interconnect_dtls_filter.h"

#include <errno.h>
#include <ov_encryption/ov_dtls.h>

static int dtls_bio_write(BIO *bio, const char *in, int size) {

    if (size <= 0 || !bio || !in)
        return -1;

    ov_interconnect_session *session =
        (ov_interconnect_session *)BIO_get_data(bio);

    /* Whether a failed write is to be repeated is told by the errno of the
     * send, taken right after it. ov_interconnect_session_send fails
     * without a system call as well (no session, no destination): it sets
     * EINVAL then, and errno is cleared before so that nothing left by an
     * earlier call is taken for the error of the send. */

    errno = 0;
    int result =
        ov_interconnect_session_send(session, (uint8_t *)in, (size_t)size);

    /* (the error of the send, taken at once: nothing runs in between) */
    int error = (result < 0) ? errno : 0;

    return ov_dtls_bio_write_result_error(bio, result, error);
}

static ov_dtls_bio_filter g_interconnect_dtls_filter =
    OV_DTLS_BIO_FILTER_INIT("Interconnect DTLS writer", dtls_bio_write);

bool ov_interconnect_dtls_filter_init(void) {
    return ov_dtls_bio_filter_init(&g_interconnect_dtls_filter);
}

void ov_interconnect_dtls_filter_deinit(void) {
    ov_dtls_bio_filter_deinit(&g_interconnect_dtls_filter);
}

BIO *ov_interconnect_dtls_bio_create(ov_interconnect_session *session) {
    return ov_dtls_bio_filter_create_bio(&g_interconnect_dtls_filter, session);
}
