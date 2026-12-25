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
        @file           ov_interconnect_dtls_filter.h
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_dtls_filter_h
#define ov_interconnect_dtls_filter_h

#include "../include/ov_interconnect_session.h"
#include <openssl/bio.h>
#include <stdbool.h>

/**
        Init the BIO method of the write BIOs. MAY be called several times
        (e.g. once for each ov_interconnect), each successful call MUST be
        followed by one call of ov_interconnect_dtls_filter_deinit.
*/
bool ov_interconnect_dtls_filter_init(void);

/**
        The method is freed with the deinit of the last init. All BIOs
        created MUST be freed before.
*/
void ov_interconnect_dtls_filter_deinit(void);

/**
        Create a write bio for the session: whatever is written is sent as
        one datagram to the media address of the session
        (ov_interconnect_session_send).

        The session MUST outlive the BIO.

        @returns NULL without ov_interconnect_dtls_filter_init
*/
BIO *ov_interconnect_dtls_bio_create(ov_interconnect_session *session);

#endif /* ov_interconnect_dtls_filter_h */
