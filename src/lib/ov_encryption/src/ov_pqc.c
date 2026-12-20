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
        @file           ov_pqc.c
        @author         Markus Töpfer

        @date           2026-12-08

        ------------------------------------------------------------------------
*/
#include "../include/ov_pqc.h"

#include <ov_log/ov_log.h>

#include <openssl/err.h>
#include <openssl/opensslv.h>
#include <ctype.h>
#include <pthread.h>
#include <string.h>
#include <strings.h>

static pthread_once_t g_pqc_probe_once = PTHREAD_ONCE_INIT;
static bool g_pqc_supported = false;

/*----------------------------------------------------------------------------*/

bool ov_pqc_policy_from_string(const char *str, ov_pqc_policy *out) {

    if (!out)
        return false;

    if (!str || (0 == str[0]) || (0 == strcasecmp(str, "hybrid"))) {
        *out = OV_PQC_POLICY_HYBRID;
        return true;
    }

    if (0 == strcasecmp(str, "strict")) {
        *out = OV_PQC_POLICY_STRICT;
        return true;
    }

    if (0 == strcasecmp(str, "classical")) {
        *out = OV_PQC_POLICY_CLASSICAL;
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

const char *ov_pqc_policy_to_string(ov_pqc_policy policy) {

    switch (policy) {
    case OV_PQC_POLICY_HYBRID:
        return "hybrid";
    case OV_PQC_POLICY_STRICT:
        return "strict";
    case OV_PQC_POLICY_CLASSICAL:
        return "classical";
    default:
        return "hybrid";
    }
}

/*----------------------------------------------------------------------------*/

static void probe_pqc_support(void) {

    SSL_CTX *ctx = SSL_CTX_new(TLS_method());
    if (!ctx)
        return;

    if (1 == SSL_CTX_set1_groups_list(ctx, OV_PQC_HYBRID_GROUPS)) {
        g_pqc_supported = true;
    } else {
        ERR_clear_error();
        g_pqc_supported = false;
    }

    SSL_CTX_free(ctx);
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_is_supported(void) {

    pthread_once(&g_pqc_probe_once, probe_pqc_support);
    return g_pqc_supported;
}

/*----------------------------------------------------------------------------*/

/* Set while a configuration which was tried on a scratch context is applied
 * to the context itself (configure_all_or_nothing): what it notes was
 * logged with the try already, each message was logged twice. Errors are
 * logged in either case. */
static _Thread_local bool applying = false;

#define PQC_NOTE(log, ...)                                                     \
    do {                                                                       \
        if (!applying)                                                         \
            log(__VA_ARGS__);                                                  \
    } while (0)

/*----------------------------------------------------------------------------*/

/* What a configuration is applied to: the context, or an SSL of it which
 * is tried first (configure_all_or_nothing) */
typedef struct {

    SSL_CTX *ctx;
    SSL *ssl;

} Target;

static int t_set_ciphersuites(const Target *t, const char *list) {
    return t->ssl ? SSL_set_ciphersuites(t->ssl, list)
                  : SSL_CTX_set_ciphersuites(t->ctx, list);
}

static int t_set_cipher_list(const Target *t, const char *list) {
    return t->ssl ? SSL_set_cipher_list(t->ssl, list)
                  : SSL_CTX_set_cipher_list(t->ctx, list);
}

static void t_set_options(const Target *t, uint64_t options) {
    if (t->ssl) {
        SSL_set_options(t->ssl, options);
    } else {
        SSL_CTX_set_options(t->ctx, options);
    }
}

static int t_set1_groups_list(const Target *t, const char *list) {
    return t->ssl ? (int)SSL_set1_groups_list(t->ssl, list)
                  : (int)SSL_CTX_set1_groups_list(t->ctx, list);
}

static int t_get_min_proto_version(const Target *t) {
    return t->ssl ? (int)SSL_get_min_proto_version(t->ssl)
                  : (int)SSL_CTX_get_min_proto_version(t->ctx);
}

static int t_set_min_proto_version(const Target *t, int version) {
    return t->ssl ? (int)SSL_set_min_proto_version(t->ssl, version)
                  : (int)SSL_CTX_set_min_proto_version(t->ctx, version);
}

static int t_set_max_proto_version(const Target *t, int version) {
    return t->ssl ? (int)SSL_set_max_proto_version(t->ssl, version)
                  : (int)SSL_CTX_set_max_proto_version(t->ctx, version);
}

/*----------------------------------------------------------------------------*/

/* Room for a list of groups (the longest one is the hybrid one) */
#define PQC_GROUPS_MAX 256

/* Appends name to the list of groups in buffer, with ':' between them */
static bool groups_append(char *buffer, size_t size, const char *name) {

    size_t used = strlen(buffer);
    size_t len = strlen(name);
    size_t separator = (used > 0) ? 1 : 0;

    // separator, name and terminating zero
    if ((used >= size) || (len >= size - used - separator))
        return false;

    if (used > 0)
        buffer[used++] = ':';

    memcpy(buffer + used, name, len + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Sets the groups of wanted (in its order) which the target accepts, each
 * one tried alone: a library context with some of the groups only failed
 * the list as a whole. set gets the list set, refused the ones left out.
 * Returns the number of groups set, 0 if none was accepted (nothing set),
 * -1 on error. */
static int set_groups_available(const Target *t, const char *wanted,
                                char *set, size_t set_size, char *refused,
                                size_t refused_size) {

    char list[PQC_GROUPS_MAX] = {0};
    char *save = NULL;
    int count = 0;

    if (!t || !wanted || !set || !refused || (0 == set_size) ||
        (0 == refused_size))
        return -1;

    set[0] = 0;
    refused[0] = 0;

    size_t len = strlen(wanted);
    if (len >= sizeof(list))
        return -1;

    memcpy(list, wanted, len + 1);

    for (char *name = strtok_r(list, ":", &save); name;
         name = strtok_r(NULL, ":", &save)) {

        if (1 == t_set1_groups_list(t, name)) {

            if (!groups_append(set, set_size, name))
                return -1;

            count++;

        } else {

            ERR_clear_error();

            if (!groups_append(refused, refused_size, name))
                return -1;
        }
    }

    if (0 == count)
        return 0;

    if (1 != t_set1_groups_list(t, set)) {
        ERR_clear_error();
        return -1;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/* true if one of the groups of the list is a PQC one */
static bool has_pqc_group(const char *list) {

    char copy[PQC_GROUPS_MAX] = {0};
    char *save = NULL;

    size_t len = strlen(list);
    if (len >= sizeof(copy))
        return false;

    memcpy(copy, list, len + 1);

    for (char *name = strtok_r(copy, ":", &save); name;
         name = strtok_r(NULL, ":", &save)) {

        if (ov_pqc_is_group_pqc(name))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool configure_ciphers_and_groups(const Target *t,
                                         ov_pqc_policy policy) {

    if (!t)
        return false;

    if (1 != t_set_ciphersuites(t, OV_PQC_TLS13_CIPHERSUITES)) {
        ov_log_error("Failed to set TLS 1.3 ciphersuites");
        ERR_clear_error();
        return false;
    }

    if (1 != t_set_cipher_list(t, OV_PQC_TLS12_CIPHERS)) {
        ov_log_error("Failed to set TLS 1.2 fallback ciphers");
        ERR_clear_error();
        return false;
    }

    uint64_t opts = SSL_OP_CIPHER_SERVER_PREFERENCE;
#ifdef SSL_OP_NO_RENEGOTIATION
    opts |= SSL_OP_NO_RENEGOTIATION;
#endif
#ifdef SSL_OP_NO_COMPRESSION
    opts |= SSL_OP_NO_COMPRESSION;
#endif
    t_set_options(t, opts);

    char set[PQC_GROUPS_MAX] = {0};
    char refused[PQC_GROUPS_MAX] = {0};
    int count = 0;

    switch (policy) {

    /* Whether ML-KEM groups are there is a matter of the library context of
     * the target (its providers), which is tried here, group by group: a
     * context with some of them only failed all of them before (strict
     * refused, hybrid classical only). ov_pqc_is_supported tells it of the
     * library context of the default, which may have other providers, or
     * none. */

    case OV_PQC_POLICY_STRICT:

        count = set_groups_available(t, OV_PQC_STRICT_GROUPS, set, sizeof(set),
                                     refused, sizeof(refused));

        if (count <= 0) {
            ov_log_error("Strict PQC policy requested, but the OpenSSL "
                         "context accepts none of the ML-KEM groups: %s",
                         OV_PQC_STRICT_GROUPS);
            ERR_clear_error();
            return false;
        }

        if (refused[0])
            PQC_NOTE(ov_log_warning,
                     "ML-KEM groups not accepted by the OpenSSL context: %s",
                     refused);

        PQC_NOTE(ov_log_debug, "Enabled strict PQC KEM groups: %s", set);
        return true;

    case OV_PQC_POLICY_CLASSICAL:

        if (1 != t_set1_groups_list(t, OV_PQC_CLASSICAL_GROUPS)) {
            ov_log_error("Failed to set classical KEM groups");
            ERR_clear_error();
            return false;
        }

        PQC_NOTE(ov_log_debug, "Enabled classical KEM groups: %s",
                     OV_PQC_CLASSICAL_GROUPS);
        return true;

    case OV_PQC_POLICY_HYBRID:

        count = set_groups_available(t, OV_PQC_HYBRID_GROUPS, set, sizeof(set),
                                     refused, sizeof(refused));

        if (count <= 0) {
            ov_log_error("Failed to set hybrid or classical KEM groups: the "
                         "OpenSSL context accepts none of %s",
                         OV_PQC_HYBRID_GROUPS);
            ERR_clear_error();
            return false;
        }

        if (!has_pqc_group(set)) {

            PQC_NOTE(ov_log_info,
                     "No ML-KEM group accepted by the OpenSSL context (%s) "
                     "- using classical fallback groups: %s",
                     refused, set);
            return true;
        }

        if (refused[0])
            PQC_NOTE(ov_log_info,
                     "KEM groups not accepted by the OpenSSL context: %s",
                     refused);

        PQC_NOTE(ov_log_debug, "Enabled hybrid PQC KEM groups: %s", set);
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool configure_tls(const Target *t, ov_pqc_policy policy) {

    if (!t)
        return false;

    if (OV_PQC_POLICY_STRICT == policy) {
        if (1 != t_set_min_proto_version(t, TLS1_3_VERSION)) {
            ov_log_error("Strict PQC policy requires TLS 1.3 minimum");
            ERR_clear_error();
            return false;
        }
    } else {
        int cur_min = (int)t_get_min_proto_version(t);
        if ((0 == cur_min) || (cur_min < TLS1_2_VERSION)) {
            if (1 != t_set_min_proto_version(t, TLS1_2_VERSION)) {
                ov_log_error(
                    "Failed to enforce TLS 1.2 minimum protocol version");
                ERR_clear_error();
                return false;
            }
        }
    }

    return configure_ciphers_and_groups(t, policy);
}

/*----------------------------------------------------------------------------*/

static bool configure_dtls(const Target *t, ov_pqc_policy policy);

/* All or nothing: the configuration is tried on an SSL of ctx first, which
 * has what ctx has (protocol versions, library context and its providers).
 * A configuration which fails half way (with the versions set, and the
 * ciphers and options, but not the groups) left ctx half configured; it
 * fails there now, and ctx is left as it was. Applied to ctx then, it fails
 * for a lack of memory only. (The scratch context of before was one of the
 * library context of the default, which may have other providers than the
 * one of ctx, or none.) */
static bool configure_all_or_nothing(SSL_CTX *ctx, ov_pqc_policy policy,
                                     bool (*configure)(const Target *,
                                                       ov_pqc_policy)) {

    if (!ctx)
        return false;

    SSL *scratch = SSL_new(ctx);
    if (!scratch) {
        ERR_clear_error();
        return false;
    }

    Target trial = {.ssl = scratch};
    bool ok = configure(&trial, policy);

    SSL_free(scratch);
    ERR_clear_error();

    if (!ok)
        return false;

    Target target = {.ctx = ctx};

    applying = true;
    ok = configure(&target, policy);
    applying = false;

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_configure_tls_ctx_with_policy(SSL_CTX *ctx, ov_pqc_policy policy) {

    return configure_all_or_nothing(ctx, policy, configure_tls);
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_configure_tls_ssl_with_policy(SSL *ssl, ov_pqc_policy policy) {

    if (!ssl)
        return false;

    Target target = {.ssl = ssl};

    // (noted with the configuration of the context, not for each connection)
    applying = true;
    bool ok = configure_tls(&target, policy);
    applying = false;

    ERR_clear_error();
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_configure_dtls_ctx_with_policy(SSL_CTX *ctx, ov_pqc_policy policy) {

    return configure_all_or_nothing(ctx, policy, configure_dtls);
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_configure_tls_ctx(SSL_CTX *ctx) {

    return ov_pqc_configure_tls_ctx_with_policy(ctx, OV_PQC_POLICY_HYBRID);
}

/*----------------------------------------------------------------------------*/

static bool configure_dtls(const Target *t, ov_pqc_policy policy) {

    if (!t)
        return false;

    if (OV_PQC_POLICY_STRICT == policy) {
#ifdef DTLS1_3_VERSION
        if (1 != t_set_min_proto_version(t, DTLS1_3_VERSION)) {
            ov_log_error("Strict PQC policy requires DTLS 1.3 minimum");
            ERR_clear_error();
            return false;
        }
        if (1 != t_set_max_proto_version(t, DTLS1_3_VERSION)) {
            ERR_clear_error();
            return false;
        }
#else
        ov_log_error("Strict PQC policy requires DTLS 1.3, unavailable in "
                     "linked OpenSSL");
        return false;
#endif
        return configure_ciphers_and_groups(t, policy);
    }

    /* Preserve an existing DTLS 1.3 minimum if already stricter than 1.2
     * (note OpenSSL DTLS version numbers decrease for newer versions). */
    int cur_min = (int)t_get_min_proto_version(t);
#ifdef DTLS1_3_VERSION
    bool keep_dtls13 = (DTLS1_3_VERSION == cur_min);
#else
    (void)cur_min;
    bool keep_dtls13 = false;
#endif
    if (!keep_dtls13 &&
        (1 != t_set_min_proto_version(t, DTLS1_2_VERSION))) {
        ERR_clear_error();
        return false;
    }

#ifdef DTLS1_3_VERSION
    if (1 != t_set_max_proto_version(t, DTLS1_3_VERSION)) {
        ERR_clear_error();
        if (1 != t_set_max_proto_version(t, DTLS1_2_VERSION)) {
            ERR_clear_error();
            return false;
        }
    }
#else
    if (1 != t_set_max_proto_version(t, DTLS1_2_VERSION)) {
        ERR_clear_error();
        return false;
    }
#endif

    return configure_ciphers_and_groups(t, policy);
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_configure_dtls_ctx(SSL_CTX *ctx) {

    return ov_pqc_configure_dtls_ctx_with_policy(ctx, OV_PQC_POLICY_HYBRID);
}

/*----------------------------------------------------------------------------*/

const char *ov_pqc_get_negotiated_group_name(const SSL *ssl) {

    if (!ssl)
        return NULL;

#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    /* Without a session (no handshake yet) there is no group: OpenSSL
     * before 3.2 reads the group of the session of ssl without checking
     * for one, SSL_get_negotiated_group crashed */
    if (!SSL_get_session(ssl))
        return NULL;

    int group = (int)SSL_get_negotiated_group((SSL *)ssl);
    if (group <= 0)
        return NULL;

#if OPENSSL_VERSION_NUMBER >= 0x30200000L
    return SSL_group_to_name((SSL *)ssl, group);
#else
    return OBJ_nid2sn(group);
#endif
#else
    return NULL;
#endif
}

/*----------------------------------------------------------------------------*/

/* true if name contains part (upper case ASCII), whatever the case of name:
 * OpenSSL names its groups in mixed case ("X25519MLKEM768"), providers and
 * configurations in lower case ("mlkem768"). strcasestr is no POSIX. */
static bool contains_upper(const char *name, const char *part) {

    size_t part_len = strlen(part);

    for (const char *at = name; *at; at++) {

        size_t i = 0;

        while ((i < part_len) && at[i] &&
               (toupper((unsigned char)at[i]) == (unsigned char)part[i]))
            i++;

        if (i == part_len)
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_pqc_is_group_pqc(const char *group_name) {

    if (!group_name)
        return false;

    return contains_upper(group_name, "MLKEM") ||
           contains_upper(group_name, "ML-KEM") ||
           contains_upper(group_name, "KYBER");
}
