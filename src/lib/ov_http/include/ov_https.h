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
*//**
        @file           ov_https.h
        @author         Markus Töpfer

        @date           2026-11-12

        Synchronous HTTPS file download client with pinned CA verification.

        ------------------------------------------------------------------------
*/
#ifndef ov_https_h
#define ov_https_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Download a file over HTTPS into @p dest_path using a pinned CA file.
 *
 *      Enforces HTTPS only (no plaintext downgrade, no redirects), TLS 1.3,
 *      strict peer certificate and hostname/IP SAN
 *      verification against @p ssl_authority, bounded connect/transfer
 *      timeouts, safe filename validation, and atomic temporary-file +
 *      fsync + rename installation.
 *
 *      @note This call is synchronous and performs blocking network/DNS I/O;
 *            do not invoke it on an event-loop thread. The timeouts do not
 *            bound the DNS lookup, the resolver of the system has its own.
 *
 *      @param ssl_authority    path to PEM CA certificate file to verify peer
 *      @param url_string       HTTPS URL (`https://host[:port]/path[?query]`)
 *      @param dest_path        destination directory (created if missing)
 *      @return                 true on HTTP 2xx download and installation,
 *                              false on error (no partial file left behind)
 */
bool ov_https_get(const char *ssl_authority, const char *url_string,
                  const char *dest_path);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_https_h */
