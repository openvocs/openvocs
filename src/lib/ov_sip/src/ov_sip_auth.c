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
        @file           ov_sip_auth.c
        @author         Markus Töpfer

        @date           2026-12-10

        HTTP Digest authentication for SIP (RFC 3261 section 22, RFC 7616,
        RFC 8760): parser and composer for challenge and credentials,
        computation and verification of the response, stateless nonces.

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_auth.h"

#include <inttypes.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

/* Size of a buffer for the hex form of any digest used here */
#define IMPL_HEX_SIZE OV_SIP_AUTH_RESPONSE_SIZE

#define IMPL_CNONCE_BYTES 16

/*
 *      Layout of a nonce:
 *
 *      <16 hex digits time> "." <32 hex digits random> "." <43 chars mac>
 *
 *      The random part begins with where the nonce is from: 4 bytes chosen
 *      at random by the process, and the number of the nonce within the
 *      process (6 bytes). The replay tracker needs them to tell the nonces
 *      created before the clock was set back from the ones created after:
 *      their times do not.
 *
 *      The mac is the HMAC-SHA-256 over all in front of the second dot,
 *      base64 encoded without padding.
 */
#define IMPL_NONCE_SECRET_MIN 16
#define IMPL_NONCE_TIME_LEN 16
#define IMPL_NONCE_RANDOM_BYTES 16
#define IMPL_NONCE_RANDOM_LEN (2 * IMPL_NONCE_RANDOM_BYTES)
#define IMPL_NONCE_ORIGIN_BYTES 4
#define IMPL_NONCE_NUMBER_BYTES 6
#define IMPL_NONCE_MAC_BYTES 32
#define IMPL_NONCE_MAC_LEN 43
#define IMPL_NONCE_SIGNED_LEN (IMPL_NONCE_TIME_LEN + 1 + IMPL_NONCE_RANDOM_LEN)
#define IMPL_NONCE_LEN (IMPL_NONCE_SIGNED_LEN + 1 + IMPL_NONCE_MAC_LEN)

/* A nonce may be that many seconds ahead of the own clock */
#define IMPL_NONCE_CLOCK_SKEW_SEC 30

_Static_assert(IMPL_NONCE_LEN < OV_SIP_AUTH_NONCE_SIZE,
               "nonce does not fit OV_SIP_AUTH_NONCE_SIZE");

/*
 *      ------------------------------------------------------------------------
 *
 *      CHARACTER CLASSES
 *
 *      ------------------------------------------------------------------------
 */

static bool is_lws(uint8_t c) {

    /* The CRLF of a folded line is whitespace as well (LWS, 25.1) */

    return (' ' == c) || ('\t' == c) || ('\r' == c) || ('\n' == c);
}

/*----------------------------------------------------------------------------*/

static bool is_ctl(uint8_t c) { return (c < 0x20) || (0x7f == c); }

/*----------------------------------------------------------------------------*/

static bool is_token_char(uint8_t c) {

    /* token = 1*(alphanum / "-" / "." / "!" / "%" / "*" / "_" / "+" / "`"
     *         / "'" / "~" ) */

    if ((c >= 'a') && (c <= 'z'))
        return true;

    if ((c >= 'A') && (c <= 'Z'))
        return true;

    if ((c >= '0') && (c <= '9'))
        return true;

    switch (c) {

    case '-':
    case '.':
    case '!':
    case '%':
    case '*':
    case '_':
    case '+':
    case '`':
    case '\'':
    case '~':
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static int hex_value(uint8_t c) {

    if ((c >= '0') && (c <= '9'))
        return c - '0';

    if ((c >= 'a') && (c <= 'f'))
        return c - 'a' + 10;

    if ((c >= 'A') && (c <= 'F'))
        return c - 'A' + 10;

    return -1;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *skip_lws(const uint8_t *ptr, const uint8_t *end) {

    while ((ptr < end) && is_lws(*ptr))
        ptr++;

    return ptr;
}

/*----------------------------------------------------------------------------*/

/* Nothing which ends a quoted string or a line: content which is written
 * between quotes as it is. */
static bool is_plain(const uint8_t *start, size_t length) {

    if (!start)
        return false;

    for (size_t i = 0; i < length; i++) {

        if (is_ctl(start[i]) || ('"' == start[i]) || ('\\' == start[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The content of a quoted string as parsed (quoted pairs still in place),
 * which may be written between quotes again. No line folding. */
static bool is_quotable(ov_memory_pointer ptr) {

    if (!ptr.start)
        return false;

    for (size_t i = 0; i < ptr.length; i++) {

        uint8_t c = ptr.start[i];

        if ('\\' == c) {

            i++;

            if (i == ptr.length)
                return false;

            c = ptr.start[i];

            if (is_ctl(c) || (c > 0x7f))
                return false;

            continue;
        }

        if ('"' == c)
            return false;

        if (is_ctl(c) && ('\t' != c))
            return false;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ALGORITHM
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    ov_sip_auth_algorithm id;
    const char *name;

} algorithm_name;

static const algorithm_name algorithm_names[] = {
    {OV_SIP_AUTH_MD5, "MD5"},
    {OV_SIP_AUTH_MD5_SESS, "MD5-sess"},
    {OV_SIP_AUTH_SHA256, "SHA-256"},
    {OV_SIP_AUTH_SHA256_SESS, "SHA-256-sess"},
    {OV_SIP_AUTH_SHA512_256, "SHA-512-256"},
    {OV_SIP_AUTH_SHA512_256_SESS, "SHA-512-256-sess"}};

#define IMPL_ALGORITHMS (sizeof(algorithm_names) / sizeof(algorithm_names[0]))

/*----------------------------------------------------------------------------*/

const char *ov_sip_auth_algorithm_to_string(ov_sip_auth_algorithm algorithm) {

    for (size_t i = 0; i < IMPL_ALGORITHMS; i++) {

        if (algorithm_names[i].id == algorithm)
            return algorithm_names[i].name;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_auth_algorithm ov_sip_auth_algorithm_from_string(const uint8_t *string,
                                                        size_t length) {

    if (!string)
        return OV_SIP_AUTH_ALGORITHM_UNKNOWN;

    ov_memory_pointer ptr = {.start = string, .length = length};

    for (size_t i = 0; i < IMPL_ALGORITHMS; i++) {

        if (ov_sip_pointer_equals_nocase(ptr, algorithm_names[i].name))
            return algorithm_names[i].id;
    }

    return OV_SIP_AUTH_ALGORITHM_UNKNOWN;
}

/*----------------------------------------------------------------------------*/

/* The hash function of the algorithm, NULL for an unknown one */
static const EVP_MD *algorithm_md(ov_sip_auth_algorithm algorithm,
                                  bool *sess) {

    bool session = false;
    const EVP_MD *md = NULL;

    switch (algorithm) {

    case OV_SIP_AUTH_MD5_SESS:
        session = true;
        OV_FALLTHROUGH;
    case OV_SIP_AUTH_MD5:
        md = EVP_md5();
        break;

    case OV_SIP_AUTH_SHA256_SESS:
        session = true;
        OV_FALLTHROUGH;
    case OV_SIP_AUTH_SHA256:
        md = EVP_sha256();
        break;

    case OV_SIP_AUTH_SHA512_256_SESS:
        session = true;
        OV_FALLTHROUGH;
    case OV_SIP_AUTH_SHA512_256:
        md = EVP_sha512_256();
        break;

    default:
        break;
    }

    if (sess)
        *sess = session;

    return md;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PARSER
 *
 *      challenge   = "Digest" LWS auth-param *( COMMA auth-param )
 *      auth-param  = token EQUAL ( token / quoted-string )
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    ov_memory_pointer name;

    /* the quotes of a quoted value are not part of the value */
    ov_memory_pointer value;

} auth_param;

/*----------------------------------------------------------------------------*/

typedef enum {

    DIRECTIVE_UNKNOWN = 0,
    DIRECTIVE_REALM,
    DIRECTIVE_NONCE,
    DIRECTIVE_OPAQUE,
    DIRECTIVE_DOMAIN,
    DIRECTIVE_ALGORITHM,
    DIRECTIVE_QOP,
    DIRECTIVE_STALE,
    DIRECTIVE_USERHASH,
    DIRECTIVE_USERNAME,
    DIRECTIVE_URI,
    DIRECTIVE_RESPONSE,
    DIRECTIVE_CNONCE,
    DIRECTIVE_NC

} directive;

typedef struct {

    directive id;
    const char *name;

} directive_name;

static const directive_name directive_names[] = {
    {DIRECTIVE_REALM, "realm"},       {DIRECTIVE_NONCE, "nonce"},
    {DIRECTIVE_OPAQUE, "opaque"},     {DIRECTIVE_DOMAIN, "domain"},
    {DIRECTIVE_ALGORITHM, "algorithm"}, {DIRECTIVE_QOP, "qop"},
    {DIRECTIVE_STALE, "stale"},       {DIRECTIVE_USERHASH, "userhash"},
    {DIRECTIVE_USERNAME, "username"}, {DIRECTIVE_URI, "uri"},
    {DIRECTIVE_RESPONSE, "response"}, {DIRECTIVE_CNONCE, "cnonce"},
    {DIRECTIVE_NC, "nc"}};

#define IMPL_DIRECTIVES (sizeof(directive_names) / sizeof(directive_names[0]))

#define DIRECTIVE_BIT(id) (UINT32_C(1) << (id))

#define IMPL_CHALLENGE_DIRECTIVES                                              \
    (DIRECTIVE_BIT(DIRECTIVE_REALM) | DIRECTIVE_BIT(DIRECTIVE_NONCE) |         \
     DIRECTIVE_BIT(DIRECTIVE_OPAQUE) | DIRECTIVE_BIT(DIRECTIVE_DOMAIN) |       \
     DIRECTIVE_BIT(DIRECTIVE_ALGORITHM) | DIRECTIVE_BIT(DIRECTIVE_QOP) |       \
     DIRECTIVE_BIT(DIRECTIVE_STALE) | DIRECTIVE_BIT(DIRECTIVE_USERHASH))

#define IMPL_CREDENTIALS_DIRECTIVES                                            \
    (DIRECTIVE_BIT(DIRECTIVE_USERNAME) | DIRECTIVE_BIT(DIRECTIVE_REALM) |      \
     DIRECTIVE_BIT(DIRECTIVE_NONCE) | DIRECTIVE_BIT(DIRECTIVE_URI) |           \
     DIRECTIVE_BIT(DIRECTIVE_RESPONSE) | DIRECTIVE_BIT(DIRECTIVE_CNONCE) |     \
     DIRECTIVE_BIT(DIRECTIVE_OPAQUE) | DIRECTIVE_BIT(DIRECTIVE_NC) |           \
     DIRECTIVE_BIT(DIRECTIVE_ALGORITHM) | DIRECTIVE_BIT(DIRECTIVE_QOP) |       \
     DIRECTIVE_BIT(DIRECTIVE_USERHASH))

/*----------------------------------------------------------------------------*/

/* The directive of that name out of those of accepted, DIRECTIVE_UNKNOWN
 * for any other */
static directive directive_find(ov_memory_pointer name, uint32_t accepted) {

    for (size_t i = 0; i < IMPL_DIRECTIVES; i++) {

        if (0 == (accepted & DIRECTIVE_BIT(directive_names[i].id)))
            continue;

        if (ov_sip_pointer_equals_nocase(name, directive_names[i].name))
            return directive_names[i].id;
    }

    return DIRECTIVE_UNKNOWN;
}

/*----------------------------------------------------------------------------*/

/*
 *      quoted-string  =  DQUOTE *(qdtext / quoted-pair ) DQUOTE
 *      quoted-pair    =  "\" (%x00-09 / %x0B-0C / %x0E-7F)
 *
 *      *pos is at the opening quote, and behind the closing one on success.
 */
static bool parse_quoted(const uint8_t **pos, const uint8_t *end,
                         ov_memory_pointer *out) {

    const uint8_t *ptr = *pos + 1;
    const uint8_t *start = ptr;

    while (ptr < end) {

        uint8_t c = *ptr;

        if ('"' == c) {

            *out = (ov_memory_pointer){.start = start,
                                       .length = (size_t)(ptr - start)};
            *pos = ptr + 1;
            return true;
        }

        if ('\\' == c) {

            if ((end - ptr) < 2)
                return false;

            c = ptr[1];

            if ((0 == c) || ('\r' == c) || ('\n' == c) || (c > 0x7f))
                return false;

            ptr += 2;
            continue;
        }

        if (is_ctl(c) && !is_lws(c))
            return false;

        ptr++;
    }

    /* no closing quote */

    return false;
}

/*----------------------------------------------------------------------------*/

/*
 *      Parse the auth-param at *pos, with the separator behind it.
 *
 *      @param pos  set behind the parameter and its comma
 *      @param last set if this was the last parameter of [*pos, end)
 *
 *      @return false if there is no well formed parameter. An empty list
 *      element ("a=b,,c=d" or a comma at the end) is malformed.
 */
static bool parse_param(const uint8_t **pos, const uint8_t *end,
                        auth_param *out, bool *last) {

    const uint8_t *ptr = skip_lws(*pos, end);
    const uint8_t *start = ptr;

    while ((ptr < end) && is_token_char(*ptr))
        ptr++;

    if (ptr == start)
        return false;

    out->name =
        (ov_memory_pointer){.start = start, .length = (size_t)(ptr - start)};

    ptr = skip_lws(ptr, end);

    if ((ptr == end) || ('=' != *ptr))
        return false;

    ptr = skip_lws(ptr + 1, end);

    if (ptr == end)
        return false;

    if ('"' == *ptr) {

        if (!parse_quoted(&ptr, end, &out->value))
            return false;

    } else {

        start = ptr;

        while ((ptr < end) && is_token_char(*ptr))
            ptr++;

        if (ptr == start)
            return false;

        out->value = (ov_memory_pointer){.start = start,
                                         .length = (size_t)(ptr - start)};
    }

    ptr = skip_lws(ptr, end);

    if (ptr == end) {

        *last = true;

    } else if (',' == *ptr) {

        *last = false;
        ptr++;

    } else {

        return false;
    }

    *pos = ptr;
    return true;
}

/*----------------------------------------------------------------------------*/

/*
 *      The scheme in front of the parameters.
 *
 *      @return the position behind "Digest" LWS, NULL for anything else
 */
static const uint8_t *parse_scheme(ov_memory_pointer value,
                                   const uint8_t **end) {

    static const char scheme[] = "Digest";
    const size_t len = sizeof(scheme) - 1;

    if (!value.start)
        return NULL;

    const uint8_t *stop = value.start + value.length;
    const uint8_t *ptr = skip_lws(value.start, stop);

    if ((size_t)(stop - ptr) < len + 1)
        return NULL;

    if (!ov_sip_pointer_equals_nocase(
            (ov_memory_pointer){.start = ptr, .length = len}, scheme))
        return NULL;

    ptr += len;

    if (!is_lws(*ptr))
        return NULL;

    *end = stop;
    return ptr;
}

/*----------------------------------------------------------------------------*/

static bool parse_bool(ov_memory_pointer value, bool *out) {

    if (ov_sip_pointer_equals_nocase(value, "true")) {
        *out = true;
        return true;
    }

    if (ov_sip_pointer_equals_nocase(value, "false")) {
        *out = false;
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* qop-options of a challenge: 1#qop-value. Options which are unknown are
 * ignored (RFC 7616 3.3). */
static void parse_qop_options(ov_memory_pointer value, bool *auth,
                              bool *auth_int) {

    const uint8_t *ptr = value.start;
    const uint8_t *end = value.start + value.length;

    while (ptr < end) {

        ptr = skip_lws(ptr, end);

        const uint8_t *start = ptr;

        while ((ptr < end) && (',' != *ptr))
            ptr++;

        const uint8_t *stop = ptr;

        while ((stop > start) && is_lws(stop[-1]))
            stop--;

        ov_memory_pointer item = {.start = start,
                                  .length = (size_t)(stop - start)};

        if (ov_sip_pointer_equals_nocase(item, "auth")) {
            *auth = true;
        } else if (ov_sip_pointer_equals_nocase(item, "auth-int")) {
            *auth_int = true;
        }

        if (ptr < end)
            ptr++;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STRING BUFFER
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    char *data;
    size_t length;
    size_t capacity;
    bool error;

} strbuf;

/*----------------------------------------------------------------------------*/

static void strbuf_add(strbuf *self, const void *data, size_t length) {

    if (self->error || (0 == length))
        return;

    if (!data || (length >= SIZE_MAX - self->length)) {
        self->error = true;
        return;
    }

    size_t required = self->length + length + 1;

    if (required > self->capacity) {

        size_t capacity = self->capacity ? self->capacity : 256;

        while (capacity < required) {

            if (capacity > SIZE_MAX / 2) {
                self->error = true;
                return;
            }

            capacity *= 2;
        }

        char *data_new = realloc(self->data, capacity);

        if (!data_new) {
            self->error = true;
            return;
        }

        self->data = data_new;
        self->capacity = capacity;
    }

    memcpy(self->data + self->length, data, length);
    self->length += length;
    self->data[self->length] = 0;
}

/*----------------------------------------------------------------------------*/

static void strbuf_add_string(strbuf *self, const char *string) {

    strbuf_add(self, string, strlen(string));
}

/*----------------------------------------------------------------------------*/

/* Add: prefix "value" for already wire-escaped quoted-string content
 * (e.g., challenge->realm / nonce / opaque copied verbatim per RFC 7616). */
static void strbuf_add_quoted_raw(strbuf *self, const char *prefix,
                                  ov_memory_pointer value) {

    strbuf_add_string(self, prefix);
    strbuf_add(self, "\"", 1);

    for (size_t i = 0; i < value.length; i++) {
        uint8_t c = value.start[i];
        if ((0 == c) || ('\r' == c) || ('\n' == c)) {
            self->error = true;
            return;
        }
    }

    strbuf_add(self, value.start, value.length);
    strbuf_add(self, "\"", 1);
}

/*----------------------------------------------------------------------------*/

/* Add: prefix "value" with RFC 7616 / RFC 3261 quoted-pair escaping.
 * Rejects CR, LF, and NUL so caller values cannot inject headers. */
static void strbuf_add_quoted(strbuf *self, const char *prefix,
                              ov_memory_pointer value) {

    strbuf_add_string(self, prefix);
    strbuf_add(self, "\"", 1);

    for (size_t i = 0; i < value.length; i++) {
        uint8_t c = value.start[i];
        if ((0 == c) || ('\r' == c) || ('\n' == c)) {
            self->error = true;
            return;
        }
        if (('"' == c) || ('\\' == c)) {
            strbuf_add(self, "\\", 1);
        }
        strbuf_add(self, &c, 1);
    }

    strbuf_add(self, "\"", 1);
}

/*----------------------------------------------------------------------------*/

/* @return the string of the buffer, NULL (all freed) after any error */
static char *strbuf_release(strbuf *self) {

    char *out = self->data;

    if (self->error || !out) {
        free(out);
        out = NULL;
    }

    *self = (strbuf){0};
    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CHALLENGE
 *
 *      ------------------------------------------------------------------------
 */

bool ov_sip_auth_challenge_parse(ov_memory_pointer value,
                                 ov_sip_auth_challenge *out) {

    ov_sip_auth_challenge challenge = {.algorithm = OV_SIP_AUTH_MD5};

    const uint8_t *end = NULL;
    uint32_t seen = 0;
    bool last = false;

    if (!out)
        goto error;

    const uint8_t *ptr = parse_scheme(value, &end);

    if (!ptr)
        goto error;

    while (!last) {

        auth_param param = {0};

        if (!parse_param(&ptr, end, &param, &last))
            goto error;

        directive id = directive_find(param.name, IMPL_CHALLENGE_DIRECTIVES);

        if (DIRECTIVE_UNKNOWN == id)
            continue;

        if (seen & DIRECTIVE_BIT(id))
            goto error;

        seen |= DIRECTIVE_BIT(id);

        switch (id) {

        case DIRECTIVE_REALM:
            challenge.realm = param.value;
            break;

        case DIRECTIVE_NONCE:
            challenge.nonce = param.value;
            break;

        case DIRECTIVE_OPAQUE:
            challenge.opaque = param.value;
            break;

        case DIRECTIVE_DOMAIN:
            challenge.domain = param.value;
            break;

        case DIRECTIVE_ALGORITHM:
            challenge.algorithm = ov_sip_auth_algorithm_from_string(
                param.value.start, param.value.length);
            break;

        case DIRECTIVE_QOP:
            parse_qop_options(param.value, &challenge.qop_auth,
                              &challenge.qop_auth_int);
            break;

        case DIRECTIVE_STALE:
            if (!parse_bool(param.value, &challenge.stale))
                goto error;
            break;

        case DIRECTIVE_USERHASH:
            if (!parse_bool(param.value, &challenge.userhash))
                goto error;
            break;

        default:
            break;
        }
    }

    if (!challenge.realm.start)
        goto error;

    if (!challenge.nonce.start || (0 == challenge.nonce.length))
        goto error;

    *out = challenge;
    return true;

error:

    if (out)
        *out = (ov_sip_auth_challenge){0};

    return false;
}

/*----------------------------------------------------------------------------*/

char *ov_sip_auth_challenge_create(const char *realm, const char *nonce,
                                   const char *opaque,
                                   ov_sip_auth_algorithm algorithm,
                                   bool qop_auth, bool qop_auth_int,
                                   bool stale) {

    strbuf buf = {0};

    if (!realm || !nonce || (0 == realm[0]) || (0 == nonce[0]))
        goto error;

    const char *name = ov_sip_auth_algorithm_to_string(algorithm);

    if (!name)
        goto error;

    /* Without qop a response is the one of RFC 2069, which is defined for
     * MD5 only (RFC 7616 3.3, RFC 8760 2.6): such a challenge could not
     * be answered. */

    if (!qop_auth && !qop_auth_int && (OV_SIP_AUTH_MD5 != algorithm))
        goto error;

    if (!is_plain((const uint8_t *)realm, strlen(realm)))
        goto error;

    if (!is_plain((const uint8_t *)nonce, strlen(nonce)))
        goto error;

    if (opaque && !is_plain((const uint8_t *)opaque, strlen(opaque)))
        goto error;

    strbuf_add_quoted(&buf, "Digest realm=",
                      ov_sip_pointer_from_string(realm));
    strbuf_add_quoted(&buf, ", nonce=", ov_sip_pointer_from_string(nonce));

    if (opaque)
        strbuf_add_quoted(&buf, ", opaque=",
                          ov_sip_pointer_from_string(opaque));

    strbuf_add_string(&buf, ", algorithm=");
    strbuf_add_string(&buf, name);

    if (qop_auth && qop_auth_int) {
        strbuf_add_string(&buf, ", qop=\"auth,auth-int\"");
    } else if (qop_auth) {
        strbuf_add_string(&buf, ", qop=\"auth\"");
    } else if (qop_auth_int) {
        strbuf_add_string(&buf, ", qop=\"auth-int\"");
    }

    if (stale)
        strbuf_add_string(&buf, ", stale=true");

    return strbuf_release(&buf);

error:

    return strbuf_release(&buf);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CREDENTIALS
 *
 *      ------------------------------------------------------------------------
 */

/* nc-value = 8LHEX */
static bool parse_nonce_count(ov_memory_pointer value, uint32_t *out) {

    if (!value.start || (8 != value.length))
        return false;

    uint32_t number = 0;

    for (size_t i = 0; i < value.length; i++) {

        int digit = hex_value(value.start[i]);

        if (digit < 0)
            return false;

        number = (number << 4) | (uint32_t)digit;
    }

    if (0 == number)
        return false;

    *out = number;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_credentials_parse(ov_memory_pointer value,
                                   ov_sip_auth_credentials *out) {

    ov_sip_auth_credentials credentials = {.algorithm = OV_SIP_AUTH_MD5};

    const uint8_t *end = NULL;
    uint32_t seen = 0;
    bool last = false;

    if (!out)
        goto error;

    const uint8_t *ptr = parse_scheme(value, &end);

    if (!ptr)
        goto error;

    while (!last) {

        auth_param param = {0};

        if (!parse_param(&ptr, end, &param, &last))
            goto error;

        directive id = directive_find(param.name, IMPL_CREDENTIALS_DIRECTIVES);

        if (DIRECTIVE_UNKNOWN == id)
            continue;

        if (seen & DIRECTIVE_BIT(id))
            goto error;

        seen |= DIRECTIVE_BIT(id);

        switch (id) {

        case DIRECTIVE_USERNAME:
            credentials.username = param.value;
            break;

        case DIRECTIVE_REALM:
            credentials.realm = param.value;
            break;

        case DIRECTIVE_NONCE:
            credentials.nonce = param.value;
            break;

        case DIRECTIVE_URI:
            credentials.uri = param.value;
            break;

        case DIRECTIVE_RESPONSE:
            credentials.response = param.value;
            break;

        case DIRECTIVE_CNONCE:
            credentials.cnonce = param.value;
            break;

        case DIRECTIVE_OPAQUE:
            credentials.opaque = param.value;
            break;

        case DIRECTIVE_NC:
            if (!parse_nonce_count(param.value, &credentials.nonce_count))
                goto error;
            credentials.nc = param.value;
            break;

        case DIRECTIVE_ALGORITHM:
            credentials.algorithm = ov_sip_auth_algorithm_from_string(
                param.value.start, param.value.length);
            break;

        case DIRECTIVE_QOP:
            if (ov_sip_pointer_equals_nocase(param.value, "auth")) {
                credentials.qop = OV_SIP_AUTH_QOP_AUTH;
            } else if (ov_sip_pointer_equals_nocase(param.value,
                                                    "auth-int")) {
                credentials.qop = OV_SIP_AUTH_QOP_AUTH_INT;
            } else {
                goto error;
            }
            break;

        case DIRECTIVE_USERHASH:
            if (!parse_bool(param.value, &credentials.userhash))
                goto error;
            break;

        default:
            break;
        }
    }

    if (!credentials.username.start || !credentials.realm.start)
        goto error;

    if (!credentials.nonce.start || (0 == credentials.nonce.length))
        goto error;

    if (!credentials.uri.start || (0 == credentials.uri.length))
        goto error;

    if (!credentials.response.start || (0 == credentials.response.length))
        goto error;

    if (OV_SIP_AUTH_QOP_NONE == credentials.qop) {

        /* RFC 2069: neither cnonce nor nc (RFC 3261 22.4) */

        if (credentials.cnonce.start || credentials.nc.start)
            goto error;

    } else {

        if (!credentials.cnonce.start || (0 == credentials.cnonce.length))
            goto error;

        if (!credentials.nc.start)
            goto error;
    }

    *out = credentials;
    return true;

error:

    if (out)
        *out = (ov_sip_auth_credentials){0};

    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      RESPONSE
 *
 *      ------------------------------------------------------------------------
 */

static void to_hex(const uint8_t *in, size_t length, char *out) {

    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < length; i++) {

        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0x0f];
    }

    out[2 * length] = 0;
}

/*----------------------------------------------------------------------------*/

/*
 *      H(part[0] ":" part[1] ":" ... ) as lowercase hex string.
 *
 *      @param out  buffer of IMPL_HEX_SIZE bytes
 */
static bool hash_parts(const EVP_MD *md, const ov_memory_pointer *parts,
                       size_t count, char *out) {

    bool result = false;

    uint8_t digest[EVP_MAX_MD_SIZE] = {0};
    unsigned int length = 0;

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();

    if (!ctx || !md || !parts || !out)
        goto error;

    if (1 != EVP_DigestInit_ex(ctx, md, NULL))
        goto error;

    for (size_t i = 0; i < count; i++) {

        if ((i > 0) && (1 != EVP_DigestUpdate(ctx, ":", 1)))
            goto error;

        if (0 == parts[i].length)
            continue;

        if (!parts[i].start)
            goto error;

        if (1 != EVP_DigestUpdate(ctx, parts[i].start, parts[i].length))
            goto error;
    }

    if (1 != EVP_DigestFinal_ex(ctx, digest, &length))
        goto error;

    if ((0 == length) || (2 * (size_t)length + 1 > IMPL_HEX_SIZE))
        goto error;

    to_hex(digest, length, out);
    result = true;

error:

    if (ctx)
        EVP_MD_CTX_free(ctx);

    OPENSSL_cleanse(digest, sizeof(digest));
    return result;
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer hex_pointer(const char *hex) {

    return (ov_memory_pointer){.start = (const uint8_t *)hex,
                               .length = strlen(hex)};
}

/*----------------------------------------------------------------------------*/

/* Maximum length supported when heap-unescaping a quoted-string parameter. */
#define IMPL_MAX_UNESCAPE_BYTES 65536

/* Unescape RFC 7616 / RFC 3261 quoted-pair sequences (`\x` -> `x`).
 * Zero-copy fast path when no backslash is present; uses caller stack buffer
 * when large enough and falls back to a bounded heap buffer for long inputs. */
static bool unescape_quoted(ov_memory_pointer in, uint8_t *buf, size_t cap,
                            uint8_t **heap_out, size_t *heap_len_out,
                            ov_memory_pointer *out) {

    if (!out)
        return false;

    if (heap_out)
        *heap_out = NULL;
    if (heap_len_out)
        *heap_len_out = 0;

    if (!in.start || (0 == in.length) || !memchr(in.start, '\\', in.length)) {
        *out = in;
        return true;
    }

    uint8_t *dst = buf;
    if (!dst || (cap < in.length)) {
        if (!heap_out || (in.length > IMPL_MAX_UNESCAPE_BYTES))
            return false;
        dst = malloc(in.length);
        if (!dst)
            return false;
        *heap_out = dst;
        if (heap_len_out)
            *heap_len_out = in.length;
    }

    size_t j = 0;
    for (size_t i = 0; i < in.length; i++) {
        if (('\\' == in.start[i]) && (i + 1 < in.length)) {
            i++;
        }
        dst[j++] = in.start[i];
    }

    *out = (ov_memory_pointer){.start = dst, .length = j};
    return true;
}

/*----------------------------------------------------------------------------*/

/* RFC 7616 3.4.4: H( unq(username) ":" unq(realm) )
 *
 * name     the name itself
 * realm    the content of a quoted-string */
static bool hash_user(const EVP_MD *md, ov_memory_pointer name,
                      ov_memory_pointer realm, char *out) {

    uint8_t buf[512] = {0};
    uint8_t *heap = NULL;

    ov_memory_pointer parts[2] = {name, {0}};

    bool result =
        unescape_quoted(realm, buf, sizeof(buf), &heap, NULL, &parts[1]) &&
        hash_parts(md, parts, 2, out);

    free(heap);
    return result;
}

/*----------------------------------------------------------------------------*/

/*
 *      RFC 7616 3.4.1 with the A1 of 3.4.2 and the A2 of 3.4.3, RFC 2069
 *      without qop.
 *
 *      @param input    as of ov_sip_auth_response, but for the nonce count
 *      @param nc       nonce count AS SENT within the credentials: this
 *                      string is what the peer computed with
 *      @param plain_name   the username is the name itself: a backslash
 *                      is a character of it. Otherwise it is the content of
 *                      a quoted-string, as the realm, the nonces and the uri
 *                      always are.
 *      @param out      buffer of OV_SIP_AUTH_RESPONSE_SIZE bytes
 */
static bool compute_response(const ov_sip_auth_input *input,
                             ov_memory_pointer nc, bool plain_name, char *out) {

    bool result = false;
    bool sess = false;

    char ha1[IMPL_HEX_SIZE] = {0};
    char ha1_sess[IMPL_HEX_SIZE] = {0};
    char ha2[IMPL_HEX_SIZE] = {0};
    char hbody[IMPL_HEX_SIZE] = {0};

    ov_memory_pointer parts[6] = {0};
    const char *qop = NULL;

    uint8_t user_buf[512] = {0};
    uint8_t realm_buf[512] = {0};
    uint8_t nonce_buf[512] = {0};
    uint8_t uri_buf[1024] = {0};
    uint8_t cnonce_buf[512] = {0};

    uint8_t *user_heap = NULL;
    uint8_t *realm_heap = NULL;
    uint8_t *nonce_heap = NULL;
    uint8_t *uri_heap = NULL;
    uint8_t *cnonce_heap = NULL;
    size_t user_heap_len = 0;
    size_t realm_heap_len = 0;
    size_t nonce_heap_len = 0;
    size_t uri_heap_len = 0;
    size_t cnonce_heap_len = 0;

    if (!input || !out)
        goto error;

    const EVP_MD *md = algorithm_md(input->algorithm, &sess);

    if (!md)
        goto error;

    if (!input->username.start || !input->realm.start ||
        !input->password.start)
        goto error;

    if (!input->nonce.start || (0 == input->nonce.length))
        goto error;

    if (!input->method.start || (0 == input->method.length))
        goto error;

    if (!input->uri.start || (0 == input->uri.length))
        goto error;

    ov_memory_pointer username = {0};
    ov_memory_pointer realm = {0};
    ov_memory_pointer nonce = {0};
    ov_memory_pointer uri = {0};
    ov_memory_pointer cnonce = {0};

    if (plain_name) {

        username = input->username;

    } else if (!unescape_quoted(input->username, user_buf, sizeof(user_buf),
                                &user_heap, &user_heap_len, &username)) {

        goto error;
    }

    if (!unescape_quoted(input->realm, realm_buf, sizeof(realm_buf),
                         &realm_heap, &realm_heap_len, &realm) ||
        !unescape_quoted(input->nonce, nonce_buf, sizeof(nonce_buf),
                         &nonce_heap, &nonce_heap_len, &nonce) ||
        !unescape_quoted(input->uri, uri_buf, sizeof(uri_buf), &uri_heap,
                         &uri_heap_len, &uri) ||
        !unescape_quoted(input->cnonce, cnonce_buf, sizeof(cnonce_buf),
                         &cnonce_heap, &cnonce_heap_len, &cnonce))
        goto error;

    switch (input->qop) {

    case OV_SIP_AUTH_QOP_NONE:

        /* RFC 2069 is MD5 only, anything else requires a qop
         * (RFC 7616 3.3, RFC 8760 2.6) */

        if (OV_SIP_AUTH_MD5 != input->algorithm)
            goto error;

        break;

    case OV_SIP_AUTH_QOP_AUTH:
        qop = "auth";
        break;

    case OV_SIP_AUTH_QOP_AUTH_INT:
        qop = "auth-int";
        break;

    default:
        goto error;
    }

    if (qop || sess) {

        if (!cnonce.start || (0 == cnonce.length))
            goto error;
    }

    if (qop && (!nc.start || (0 == nc.length)))
        goto error;

    /* H(A1) */

    parts[0] = username;
    parts[1] = realm;
    parts[2] = input->password;

    if (!hash_parts(md, parts, 3, ha1))
        goto error;

    if (sess) {

        parts[0] = hex_pointer(ha1);
        parts[1] = nonce;
        parts[2] = cnonce;

        if (!hash_parts(md, parts, 3, ha1_sess))
            goto error;

        memcpy(ha1, ha1_sess, sizeof(ha1));
    }

    /* H(A2) */

    parts[0] = input->method;
    parts[1] = uri;

    if (OV_SIP_AUTH_QOP_AUTH_INT == input->qop) {

        /* A request without body is hashed as an empty one
         * (RFC 3261 22.4) */

        ov_memory_pointer body = input->body;

        if (!body.start)
            body.length = 0;

        if (!hash_parts(md, &body, 1, hbody))
            goto error;

        parts[2] = hex_pointer(hbody);

        if (!hash_parts(md, parts, 3, ha2))
            goto error;

    } else {

        if (!hash_parts(md, parts, 2, ha2))
            goto error;
    }

    /* response */

    parts[0] = hex_pointer(ha1);
    parts[1] = nonce;

    if (qop) {

        parts[2] = nc;
        parts[3] = cnonce;
        parts[4] = ov_sip_pointer_from_string(qop);
        parts[5] = hex_pointer(ha2);

        if (!hash_parts(md, parts, 6, out))
            goto error;

    } else {

        parts[2] = hex_pointer(ha2);

        if (!hash_parts(md, parts, 3, out))
            goto error;
    }

    result = true;

error:

    OPENSSL_cleanse(ha1, sizeof(ha1));
    OPENSSL_cleanse(ha1_sess, sizeof(ha1_sess));
    OPENSSL_cleanse(parts, sizeof(parts));
    OPENSSL_cleanse(user_buf, sizeof(user_buf));
    OPENSSL_cleanse(realm_buf, sizeof(realm_buf));
    OPENSSL_cleanse(nonce_buf, sizeof(nonce_buf));
    OPENSSL_cleanse(uri_buf, sizeof(uri_buf));
    OPENSSL_cleanse(cnonce_buf, sizeof(cnonce_buf));

    if (user_heap) {
        OPENSSL_cleanse(user_heap, user_heap_len);
        free(user_heap);
    }
    if (realm_heap) {
        OPENSSL_cleanse(realm_heap, realm_heap_len);
        free(realm_heap);
    }
    if (nonce_heap) {
        OPENSSL_cleanse(nonce_heap, nonce_heap_len);
        free(nonce_heap);
    }
    if (uri_heap) {
        OPENSSL_cleanse(uri_heap, uri_heap_len);
        free(uri_heap);
    }
    if (cnonce_heap) {
        OPENSSL_cleanse(cnonce_heap, cnonce_heap_len);
        free(cnonce_heap);
    }

    if (!result && out)
        out[0] = 0;

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_response(const ov_sip_auth_input *input, char *out,
                          size_t size) {

    char nc[9] = {0};

    if (!input || !out || (size < OV_SIP_AUTH_RESPONSE_SIZE))
        return false;

    ov_memory_pointer count = {0};

    if (OV_SIP_AUTH_QOP_NONE != input->qop) {

        /* The first use of a nonce is counted as 1 */

        if (0 == input->nonce_count) {
            out[0] = 0;
            return false;
        }

        snprintf(nc, sizeof(nc), "%08" PRIx32, input->nonce_count);
        count = hex_pointer(nc);
    }

    return compute_response(input, count, false, out);
}

/*----------------------------------------------------------------------------*/

char *ov_sip_auth_credentials_create(const ov_sip_auth_challenge *challenge,
                                     const char *username,
                                     const char *password, const char *method,
                                     const char *uri, ov_memory_pointer body,
                                     uint32_t nonce_count) {

    strbuf buf = {0};

    char response[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char userhash[IMPL_HEX_SIZE] = {0};
    char cnonce[2 * IMPL_CNONCE_BYTES + 1] = {0};
    char nc[9] = {0};

    if (!challenge || !username || !password || !method || !uri)
        goto error;

    if ((0 == username[0]) || (0 == method[0]) || (0 == uri[0]))
        goto error;

    const EVP_MD *md = algorithm_md(challenge->algorithm, NULL);
    const char *algorithm =
        ov_sip_auth_algorithm_to_string(challenge->algorithm);

    if (!md || !algorithm)
        goto error;

    /* What is sent back to the server as it was received: it MUST be
     * something which may be written between quotes again. */

    if (!is_quotable(challenge->realm) || !is_quotable(challenge->nonce))
        goto error;

    if (0 == challenge->nonce.length)
        goto error;

    if (challenge->opaque.start && !is_quotable(challenge->opaque))
        goto error;

    if (!is_plain((const uint8_t *)uri, strlen(uri)))
        goto error;

    if (!body.start)
        body.length = 0;

    ov_sip_auth_input input = {.algorithm = challenge->algorithm,
                               .username = ov_sip_pointer_from_string(username),
                               .realm = challenge->realm,
                               .password = ov_sip_pointer_from_string(password),
                               .nonce = challenge->nonce,
                               .nonce_count = nonce_count,
                               .method = ov_sip_pointer_from_string(method),
                               .uri = ov_sip_pointer_from_string(uri),
                               .body = body};

    if (challenge->qop_auth_int &&
        ((body.length > 0) || !challenge->qop_auth)) {

        /* If auth-int is all the server offers it is used without a body
         * too, with the hash of an empty one. */

        input.qop = OV_SIP_AUTH_QOP_AUTH_INT;

    } else if (challenge->qop_auth) {

        input.qop = OV_SIP_AUTH_QOP_AUTH;

    } else {

        input.qop = OV_SIP_AUTH_QOP_NONE;
    }

    ov_memory_pointer count = {0};

    if (OV_SIP_AUTH_QOP_NONE != input.qop) {

        uint8_t random[IMPL_CNONCE_BYTES] = {0};

        if (0 == nonce_count)
            goto error;

        if (!ov_random_bytes(random, sizeof(random)))
            goto error;

        to_hex(random, sizeof(random), cnonce);
        input.cnonce = hex_pointer(cnonce);

        snprintf(nc, sizeof(nc), "%08" PRIx32, nonce_count);
        count = hex_pointer(nc);
    }

    if (!compute_response(&input, count, true, response))
        goto error;

    ov_memory_pointer name = input.username;

    if (challenge->userhash) {

        if (!hash_user(md, input.username, input.realm, userhash))
            goto error;

        name = hex_pointer(userhash);

    } else {

        // (a quote or a backslash is escaped)
        for (size_t i = 0; i < name.length; i++) {
            if (is_ctl(name.start[i]))
                goto error;
        }
    }

    strbuf_add_quoted(&buf, "Digest username=", name);
    strbuf_add_quoted_raw(&buf, ", realm=", challenge->realm);
    strbuf_add_quoted_raw(&buf, ", nonce=", challenge->nonce);
    strbuf_add_quoted(&buf, ", uri=", input.uri);
    strbuf_add_quoted(&buf, ", response=", hex_pointer(response));

    strbuf_add_string(&buf, ", algorithm=");
    strbuf_add_string(&buf, algorithm);

    if (OV_SIP_AUTH_QOP_NONE != input.qop)
        strbuf_add_quoted(&buf, ", cnonce=", input.cnonce);

    if (challenge->opaque.start)
        strbuf_add_quoted_raw(&buf, ", opaque=", challenge->opaque);

    if (OV_SIP_AUTH_QOP_NONE != input.qop) {

        strbuf_add_string(&buf, (OV_SIP_AUTH_QOP_AUTH_INT == input.qop)
                                    ? ", qop=auth-int"
                                    : ", qop=auth");

        strbuf_add_string(&buf, ", nc=");
        strbuf_add_string(&buf, nc);
    }

    if (challenge->userhash)
        strbuf_add_string(&buf, ", userhash=true");

    return strbuf_release(&buf);

error:

    return strbuf_release(&buf);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_userhash(ov_sip_auth_algorithm algorithm,
                          const char *username, ov_memory_pointer realm,
                          char *out, size_t size) {

    char hash[IMPL_HEX_SIZE] = {0};

    if (!username || !realm.start || !out || (size < IMPL_HEX_SIZE))
        return false;

    const EVP_MD *md = algorithm_md(algorithm, NULL);
    if (!md)
        return false;

    if (!hash_user(md, ov_sip_pointer_from_string(username), realm, hash))
        return false;

    memcpy(out, hash, IMPL_HEX_SIZE);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Whether the username of credentials is the one of a user: the name
 * itself, or its hash with userhash (RFC 7616 3.4.4). Compared in
 * constant time, the hex digits of a hash without case. */
static bool username_matches(const ov_sip_auth_credentials *credentials,
                             const char *username) {

    char hash[IMPL_HEX_SIZE] = {0};
    char received[IMPL_HEX_SIZE] = {0};

    ov_memory_pointer name = credentials->username;

    if (!name.start)
        return false;

    if (!credentials->userhash) {

        uint8_t unescaped_buf[512] = {0};
        uint8_t *unescaped_heap = NULL;
        size_t unescaped_heap_len = 0;
        ov_memory_pointer unescaped = {0};
        if (!unescape_quoted(name, unescaped_buf, sizeof(unescaped_buf),
                             &unescaped_heap, &unescaped_heap_len, &unescaped))
            return false;

        size_t length = strlen(username);
        bool match = (length == unescaped.length) &&
                     (0 == CRYPTO_memcmp(username, unescaped.start, length));
        OPENSSL_cleanse(unescaped_buf, sizeof(unescaped_buf));
        if (unescaped_heap) {
            OPENSSL_cleanse(unescaped_heap, unescaped_heap_len);
            free(unescaped_heap);
        }
        return match;
    }

    if (!ov_sip_auth_userhash(credentials->algorithm, username,
                              credentials->realm, hash, sizeof(hash)))
        return false;

    size_t length = strlen(hash);

    if ((0 == length) || (length != name.length))
        return false;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = name.start[i];

        if ((c >= 'A') && (c <= 'F'))
            c = (uint8_t)(c - 'A' + 'a');

        received[i] = (char)c;
    }

    return (0 == CRYPTO_memcmp(hash, received, length));
}

/*----------------------------------------------------------------------------*/

/* username     NULL: the username of the credentials is the one of the
 *              user (not possible with userhash) */
static bool credentials_verify(const ov_sip_auth_credentials *credentials,
                               const char *username, const char *password,
                               const char *method, ov_memory_pointer body) {

    bool result = false;

    char expected[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char received[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    if (!credentials || !password || !method)
        goto error;

    /* With userhash the username of the credentials is a hash: the name
     * the response was computed with is the one of the caller, who
     * found the user with that hash (ov_sip_auth_userhash). */

    ov_memory_pointer name = credentials->username;

    if (username) {

        if (!username_matches(credentials, username))
            goto error;

        name = ov_sip_pointer_from_string(username);

    } else if (credentials->userhash) {

        goto error;
    }

    if (!credentials->response.start)
        goto error;

    if (!body.start)
        body.length = 0;

    ov_sip_auth_input input = {.algorithm = credentials->algorithm,
                               .qop = credentials->qop,
                               .username = name,
                               .realm = credentials->realm,
                               .password = ov_sip_pointer_from_string(password),
                               .nonce = credentials->nonce,
                               .cnonce = credentials->cnonce,
                               .nonce_count = credentials->nonce_count,
                               .method = ov_sip_pointer_from_string(method),
                               .uri = credentials->uri,
                               .body = body};

    ov_memory_pointer count = {0};

    if (OV_SIP_AUTH_QOP_NONE != credentials->qop) {

        if (!credentials->nc.start || (8 != credentials->nc.length) ||
            (0 == credentials->nonce_count))
            goto error;

        count = credentials->nc;
    }

    if (!compute_response(&input, count, NULL != username, expected))
        goto error;

    size_t length = strlen(expected);

    if ((0 == length) || (credentials->response.length != length))
        goto error;

    /* request-digest is LHEX, but upper case digits are the same number */

    for (size_t i = 0; i < length; i++) {

        uint8_t c = credentials->response.start[i];

        if ((c >= 'A') && (c <= 'F'))
            c = (uint8_t)(c - 'A' + 'a');

        received[i] = (char)c;
    }

    result = (0 == CRYPTO_memcmp(expected, received, length));

error:

    OPENSSL_cleanse(expected, sizeof(expected));
    OPENSSL_cleanse(received, sizeof(received));

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_credentials_verify(const ov_sip_auth_credentials *credentials,
                                    const char *password, const char *method,
                                    ov_memory_pointer body) {

    return credentials_verify(credentials, NULL, password, method, body);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_credentials_verify_user(
    const ov_sip_auth_credentials *credentials, const char *username,
    const char *password, const char *method, ov_memory_pointer body) {

    if (!username)
        return false;

    return credentials_verify(credentials, username, password, method, body);
}

/*----------------------------------------------------------------------------*/

/* How strong the hash of an algorithm is, to compare what a client chose
 * with what the server offered. -sess does not change the hash. SHA-256
 * and SHA-512/256 are of the same strength. 0: not usable. */
static int algorithm_strength(ov_sip_auth_algorithm algorithm) {

    switch (algorithm) {

    case OV_SIP_AUTH_MD5:
    case OV_SIP_AUTH_MD5_SESS:
        return 1;

    case OV_SIP_AUTH_SHA256:
    case OV_SIP_AUTH_SHA256_SESS:
    case OV_SIP_AUTH_SHA512_256:
    case OV_SIP_AUTH_SHA512_256_SESS:
        return 2;

    default:
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_credentials_verify_offered(
    const ov_sip_auth_credentials *credentials,
    ov_sip_auth_algorithm weakest_offered, const char *username,
    const char *password, const char *method, ov_memory_pointer body) {

    if (!credentials)
        return false;

    int offered = algorithm_strength(weakest_offered);

    if (0 == offered)
        return false;

    /* The algorithm of the credentials is chosen by the client (MD5 if
     * it sent none): a response with a weaker hash than every challenge
     * of the server is a downgrade, whatever the response is. */

    if (algorithm_strength(credentials->algorithm) < offered)
        return false;

    return credentials_verify(credentials, username, password, method, body);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      NONCE
 *
 *      ------------------------------------------------------------------------
 */

/*
 *      @param out  buffer of IMPL_NONCE_MAC_LEN + 1 bytes
 */
static bool nonce_mac(const uint8_t *secret, size_t secret_len,
                      const uint8_t *data, size_t length, char *out) {

    bool result = false;

    uint8_t mac[EVP_MAX_MD_SIZE] = {0};
    unsigned int mac_len = 0;

    /* 4 characters for each 3 bytes started, with terminator */
    char encoded[4 * ((IMPL_NONCE_MAC_BYTES + 2) / 3) + 1] = {0};

    if (!secret || (secret_len < IMPL_NONCE_SECRET_MIN) ||
        (secret_len > INT_MAX))
        goto error;

    if (!HMAC(EVP_sha256(), secret, (int)secret_len, data, length, mac,
              &mac_len))
        goto error;

    if (IMPL_NONCE_MAC_BYTES != mac_len)
        goto error;

    int len = EVP_EncodeBlock((unsigned char *)encoded, mac, (int)mac_len);

    /* 32 bytes are 43 characters and one "=" of padding */

    if (len != IMPL_NONCE_MAC_LEN + 1)
        goto error;

    memcpy(out, encoded, IMPL_NONCE_MAC_LEN);
    out[IMPL_NONCE_MAC_LEN] = 0;

    result = true;

error:

    OPENSSL_cleanse(mac, sizeof(mac));
    OPENSSL_cleanse(encoded, sizeof(encoded));

    return result;
}

/*----------------------------------------------------------------------------*/

/* The process the nonces are from (upper half), chosen at random for its PID
 * (lower half): a child of a fork chooses its own. 0: not chosen yet. */
static _Atomic uint64_t g_nonce_origin = 0;

/* The number of the next nonce of the process */
static _Atomic uint64_t g_nonce_number = 1;

static bool nonce_origin(uint32_t *origin) {

    const uint32_t pid = (uint32_t)getpid();
    uint64_t known = atomic_load(&g_nonce_origin);

    while ((uint32_t)known != pid) {

        uint8_t bytes[IMPL_NONCE_ORIGIN_BYTES] = {0};

        if (!ov_random_bytes(bytes, sizeof(bytes)))
            return false;

        uint32_t chosen = 0;
        for (size_t i = 0; i < sizeof(bytes); i++)
            chosen = (chosen << 8) | bytes[i];

        const uint64_t next = ((uint64_t)chosen << 32) | pid;

        // (another thread may have been faster: known is what it chose)
        if (atomic_compare_exchange_strong(&g_nonce_origin, &known, next))
            known = next;
    }

    *origin = (uint32_t)(known >> 32);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_nonce_create(const uint8_t *secret, size_t secret_len,
                              uint64_t now_sec, char *out, size_t size) {

    uint8_t random[IMPL_NONCE_RANDOM_BYTES] = {0};
    uint32_t origin = 0;

    if (!out || (0 == size))
        return false;

    out[0] = 0;

    if (!secret || (secret_len < IMPL_NONCE_SECRET_MIN))
        goto error;

    if (size < OV_SIP_AUTH_NONCE_SIZE)
        goto error;

    if (!ov_random_bytes(random, sizeof(random)) || !nonce_origin(&origin))
        goto error;

    const uint64_t number = atomic_fetch_add(&g_nonce_number, 1);

    for (size_t i = 0; i < IMPL_NONCE_ORIGIN_BYTES; i++)
        random[i] =
            (uint8_t)(origin >> (8 * (IMPL_NONCE_ORIGIN_BYTES - 1 - i)));

    for (size_t i = 0; i < IMPL_NONCE_NUMBER_BYTES; i++)
        random[IMPL_NONCE_ORIGIN_BYTES + i] =
            (uint8_t)(number >> (8 * (IMPL_NONCE_NUMBER_BYTES - 1 - i)));

    snprintf(out, size, "%016" PRIx64 ".", now_sec);

    to_hex(random, sizeof(random), out + IMPL_NONCE_TIME_LEN + 1);

    out[IMPL_NONCE_SIGNED_LEN] = '.';

    if (!nonce_mac(secret, secret_len, (const uint8_t *)out,
                   IMPL_NONCE_SIGNED_LEN, out + IMPL_NONCE_SIGNED_LEN + 1))
        goto error;

    return true;

error:

    out[0] = 0;
    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_lower_hex(const uint8_t *start, size_t length) {

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        if (!(((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'f'))))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_sip_auth_nonce_state ov_sip_auth_nonce_check(const uint8_t *secret,
                                                size_t secret_len,
                                                ov_memory_pointer nonce,
                                                uint64_t now_sec,
                                                uint64_t max_age_sec) {

    ov_sip_auth_nonce_state state = OV_SIP_AUTH_NONCE_INVALID;

    char mac[IMPL_NONCE_MAC_LEN + 1] = {0};

    if (!secret || (secret_len < IMPL_NONCE_SECRET_MIN))
        goto error;

    if (!nonce.start || (IMPL_NONCE_LEN != nonce.length))
        goto error;

    const uint8_t *random = nonce.start + IMPL_NONCE_TIME_LEN + 1;

    if (('.' != nonce.start[IMPL_NONCE_TIME_LEN]) ||
        ('.' != nonce.start[IMPL_NONCE_SIGNED_LEN]))
        goto error;

    if (!is_lower_hex(nonce.start, IMPL_NONCE_TIME_LEN) ||
        !is_lower_hex(random, IMPL_NONCE_RANDOM_LEN))
        goto error;

    if (!nonce_mac(secret, secret_len, nonce.start, IMPL_NONCE_SIGNED_LEN,
                   mac))
        goto error;

    if (0 != CRYPTO_memcmp(mac, nonce.start + IMPL_NONCE_SIGNED_LEN + 1,
                           IMPL_NONCE_MAC_LEN))
        goto error;

    /* It is a nonce of this server: the time is the one written */

    uint64_t created = 0;

    for (size_t i = 0; i < IMPL_NONCE_TIME_LEN; i++)
        created = (created << 4) | (uint64_t)hex_value(nonce.start[i]);

    if (created > now_sec) {

        if ((created - now_sec) <= IMPL_NONCE_CLOCK_SKEW_SEC)
            state = OV_SIP_AUTH_NONCE_VALID;

    } else if ((now_sec - created) > max_age_sec) {

        state = OV_SIP_AUTH_NONCE_STALE;

    } else {

        state = OV_SIP_AUTH_NONCE_VALID;
    }

error:

    OPENSSL_cleanse(mac, sizeof(mac));
    return state;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      NONCE-COUNT REPLAY TRACKER
 *
 *      ------------------------------------------------------------------------
 */

#define IMPL_REPLAY_DEFAULT_CAPACITY 4096
#define IMPL_REPLAY_DEFAULT_MAX_AGE_SEC 300
#define IMPL_REPLAY_MAX_NONCE_LEN 256

/* A time this much before the latest one is no clock set back: the caller got
 * it before it waited for its lock, or the clock is adjusted. The latest one
 * is used then. */
#define IMPL_REPLAY_CLOCK_BACK_SEC 10

typedef struct ReplayEntry {

    struct ReplayEntry *hash_next;
    struct ReplayEntry *lru_prev;
    struct ReplayEntry *lru_next;

    char nonce[IMPL_REPLAY_MAX_NONCE_LEN];
    size_t nonce_len;
    uint32_t last_nc;
    uint64_t last_seen_sec;
    bool in_use;

} ReplayEntry;

struct ov_sip_auth_replay {

    ReplayEntry *pool;
    ReplayEntry **buckets;
    size_t capacity;
    size_t num_buckets;
    size_t used;
    uint64_t max_age_sec;
    uint64_t seed;

    ReplayEntry *lru_head; /* most recently used */
    ReplayEntry *lru_tail; /* least recently used */

    /* What is known about the nonces evicted while still in their
     * window: nothing but the latest time one of them was seen and the
     * latest time one of them was created. A nonce not in the table that
     * can be one of them must not start a new count. */
    bool evicted;
    uint64_t evicted_seen_sec;
    uint64_t evicted_created_sec;

    /* The latest time given */
    uint64_t latest_sec;

    /* The clock was set back, and the table started anew. A nonce created
     * before is refused as stale: it may be one of the table which is gone,
     * or one which left its window by the former clock and is within it
     * by the new one. */
    struct {

        bool set;
        uint64_t number;     // the first nonce of this process after it
        uint64_t latest_sec; // the time of the former clock
        uint64_t since_sec;  // the time of the new one

    } former;
};

/*----------------------------------------------------------------------------*/

/* The time of creation written in a nonce of ov_sip_auth_nonce_create.
 * false for a nonce of another form: its time of creation is unknown. */
static bool replay_nonce_created(const uint8_t *nonce, size_t length,
                                 uint64_t *created) {

    if (IMPL_NONCE_LEN != length)
        return false;

    if (('.' != nonce[IMPL_NONCE_TIME_LEN]) ||
        ('.' != nonce[IMPL_NONCE_SIGNED_LEN]))
        return false;

    uint64_t value = 0;

    for (size_t i = 0; i < IMPL_NONCE_TIME_LEN; i++) {

        uint8_t c = nonce[i];

        if (!(((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'f'))))
            return false;

        value = (value << 4) | (uint64_t)hex_value(c);
    }

    *created = value;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool replay_expired(const ov_sip_auth_replay *self, uint64_t seen_sec,
                           uint64_t now_sec) {

    return (now_sec >= seen_sec) && ((now_sec - seen_sec) > self->max_age_sec);
}

/*----------------------------------------------------------------------------*/

/* The number of a nonce this process created. false for any other one. */
static bool replay_nonce_number(const uint8_t *nonce, size_t length,
                                uint64_t *number) {

    uint64_t created = 0;
    const uint64_t known = atomic_load(&g_nonce_origin);

    if ((0 == known) || !replay_nonce_created(nonce, length, &created))
        return false;

    const uint8_t *hex = nonce + IMPL_NONCE_TIME_LEN + 1;

    if (!is_lower_hex(hex, IMPL_NONCE_RANDOM_LEN))
        return false;

    uint64_t from = 0;
    uint64_t value = 0;

    for (size_t i = 0; i < 2 * IMPL_NONCE_ORIGIN_BYTES; i++)
        from = (from << 4) | (uint64_t)hex_value(hex[i]);

    hex += 2 * IMPL_NONCE_ORIGIN_BYTES;

    for (size_t i = 0; i < 2 * IMPL_NONCE_NUMBER_BYTES; i++)
        value = (value << 4) | (uint64_t)hex_value(hex[i]);

    if (from != (known >> 32))
        return false;

    *number = value;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The clock was set back: nothing tells any more what is within its window,
 * so the table starts anew. */
static void replay_clock_set_back(ov_sip_auth_replay *self, uint64_t now_sec) {

    if (!self->former.set || (self->latest_sec > self->former.latest_sec))
        self->former.latest_sec = self->latest_sec;

    self->former.set = true;
    self->former.number = atomic_load(&g_nonce_number);
    self->former.since_sec = now_sec;
    self->latest_sec = now_sec;

    memset(self->buckets, 0, self->num_buckets * sizeof(ReplayEntry *));
    memset(self->pool, 0, self->capacity * sizeof(ReplayEntry));
    self->used = 0;
    self->lru_head = NULL;
    self->lru_tail = NULL;
    self->evicted = false;
    self->evicted_seen_sec = 0;
    self->evicted_created_sec = 0;
}

/*----------------------------------------------------------------------------*/

/* Whether a nonce that is not in the table can be one created before the
 * clock was set back */
static bool replay_maybe_former(const ov_sip_auth_replay *self,
                                ov_memory_pointer nonce, uint64_t now_sec) {

    uint64_t number = 0;
    uint64_t created = 0;

    if (!self->former.set)
        return false;

    if (replay_nonce_number(nonce.start, nonce.length, &number))
        return number < self->former.number;

    /* Of another process (with the same secret): there is its time only.
     * (Its clock may be some seconds ahead.) */

    if (replay_nonce_created(nonce.start, nonce.length, &created))
        return created <= self->former.latest_sec + IMPL_NONCE_CLOCK_SKEW_SEC;

    /* Of any other form: as long as an entry of the table is kept */

    return !replay_expired(self, self->former.since_sec, now_sec);
}

/*----------------------------------------------------------------------------*/

/* Whether a nonce that is not in the table can be one that was evicted
 * within its window. Its count is lost then: it is not known which
 * requests with it were accepted already. */
static bool replay_maybe_evicted(const ov_sip_auth_replay *self,
                                 ov_memory_pointer nonce, uint64_t now_sec) {

    if (!self->evicted)
        return false;

    /* Every evicted nonce has left its window: each of them may start a
     * new count, as an expired entry of the table may. */

    if (replay_expired(self, self->evicted_seen_sec, now_sec))
        return false;

    uint64_t created = 0;

    if (!replay_nonce_created(nonce.start, nonce.length, &created))
        return true;

    /* Created after every evicted nonce: it is none of them. */

    return created <= self->evicted_created_sec;
}

/*----------------------------------------------------------------------------*/

/* Remember what is needed of an entry that is about to be evicted. */
static void replay_note_eviction(ov_sip_auth_replay *self,
                                 const ReplayEntry *e, uint64_t now_sec) {

    if (replay_expired(self, e->last_seen_sec, now_sec))
        return;

    /* A nonce of unknown form was created when it was last seen at the
     * latest. */

    uint64_t created = e->last_seen_sec;

    if (!replay_nonce_created((const uint8_t *)e->nonce, e->nonce_len,
                              &created))
        created = e->last_seen_sec;

    if (!self->evicted) {

        self->evicted = true;
        self->evicted_seen_sec = e->last_seen_sec;
        self->evicted_created_sec = created;
        return;
    }

    if (e->last_seen_sec > self->evicted_seen_sec)
        self->evicted_seen_sec = e->last_seen_sec;

    if (created > self->evicted_created_sec)
        self->evicted_created_sec = created;
}

/*----------------------------------------------------------------------------*/

static size_t replay_bucket(const ov_sip_auth_replay *self, const uint8_t *data,
                            size_t len) {

    uint64_t h = 0xcbf29ce484222325ULL ^ self->seed;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 0x100000001b3ULL;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return (size_t)(h % self->num_buckets);
}

/*----------------------------------------------------------------------------*/

static void replay_lru_unlink(ov_sip_auth_replay *self, ReplayEntry *e) {

    if (e->lru_prev) {
        e->lru_prev->lru_next = e->lru_next;
    } else if (self->lru_head == e) {
        self->lru_head = e->lru_next;
    }

    if (e->lru_next) {
        e->lru_next->lru_prev = e->lru_prev;
    } else if (self->lru_tail == e) {
        self->lru_tail = e->lru_prev;
    }

    e->lru_prev = NULL;
    e->lru_next = NULL;
}

/*----------------------------------------------------------------------------*/

static void replay_lru_push_front(ov_sip_auth_replay *self, ReplayEntry *e) {

    e->lru_prev = NULL;
    e->lru_next = self->lru_head;

    if (self->lru_head) {
        self->lru_head->lru_prev = e;
    } else {
        self->lru_tail = e;
    }

    self->lru_head = e;
}

/*----------------------------------------------------------------------------*/

static void replay_hash_unlink(ov_sip_auth_replay *self, ReplayEntry *e) {

    size_t b = replay_bucket(self, (const uint8_t *)e->nonce, e->nonce_len);
    ReplayEntry **pp = &self->buckets[b];

    while (*pp) {
        if (*pp == e) {
            *pp = e->hash_next;
            e->hash_next = NULL;
            return;
        }
        pp = &(*pp)->hash_next;
    }
}

/*----------------------------------------------------------------------------*/

ov_sip_auth_replay *
ov_sip_auth_replay_create(ov_sip_auth_replay_config config) {

    size_t cap =
        (0 == config.capacity) ? IMPL_REPLAY_DEFAULT_CAPACITY : config.capacity;
    uint64_t age = (0 == config.max_age_sec) ? IMPL_REPLAY_DEFAULT_MAX_AGE_SEC
                                             : config.max_age_sec;

    if (cap > (SIZE_MAX / sizeof(ReplayEntry)))
        return NULL;

    /* Choose ~2x bucket count (capped) for O(1) average lookup. */
    size_t nbuckets = (cap <= (SIZE_MAX / 2)) ? (cap * 2) : cap;
    if (nbuckets < 16)
        nbuckets = 16;
    if (nbuckets > (SIZE_MAX / sizeof(ReplayEntry *)))
        return NULL;

    ov_sip_auth_replay *self = calloc(1, sizeof(ov_sip_auth_replay));
    if (!self)
        return NULL;

    self->pool = calloc(cap, sizeof(ReplayEntry));
    self->buckets = calloc(nbuckets, sizeof(ReplayEntry *));
    if (!self->pool || !self->buckets) {
        return ov_sip_auth_replay_free(self);
    }

    self->capacity = cap;
    self->num_buckets = nbuckets;
    self->max_age_sec = age;

    uint8_t seed_bytes[sizeof(uint64_t)] = {0};
    if (ov_random_bytes(seed_bytes, sizeof(seed_bytes))) {
        memcpy(&self->seed, seed_bytes, sizeof(self->seed));
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_sip_auth_replay *ov_sip_auth_replay_free(ov_sip_auth_replay *self) {

    if (!self)
        return NULL;

    free(self->buckets);
    free(self->pool);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_auth_replay_result
ov_sip_auth_replay_check_nonce(ov_sip_auth_replay *self,
                               ov_memory_pointer nonce, uint32_t nonce_count,
                               uint64_t now_sec) {

    if (!self || !nonce.start || (0 == nonce.length) ||
        (nonce.length > IMPL_REPLAY_MAX_NONCE_LEN) || (0 == nonce_count))
        return OV_SIP_AUTH_REPLAY_REFUSED;

    if (now_sec >= self->latest_sec) {
        self->latest_sec = now_sec;
    } else if (self->latest_sec - now_sec > IMPL_REPLAY_CLOCK_BACK_SEC) {
        replay_clock_set_back(self, now_sec);
    } else {
        now_sec = self->latest_sec;
    }

    size_t b = replay_bucket(self, nonce.start, nonce.length);

    for (ReplayEntry *e = self->buckets[b]; e; e = e->hash_next) {

        if ((e->nonce_len == nonce.length) &&
            (0 == memcmp(e->nonce, nonce.start, nonce.length))) {

            /* Not seen within the window: the nonce is older than that,
             * it is stale. A count which started anew made each request
             * recorded with it one to send again (nc from 1 on). */
            if (replay_expired(self, e->last_seen_sec, now_sec))
                return OV_SIP_AUTH_REPLAY_STALE;

            if (nonce_count <= e->last_nc)
                return OV_SIP_AUTH_REPLAY_REFUSED;

            e->last_nc = nonce_count;
            e->last_seen_sec = now_sec;
            replay_lru_unlink(self, e);
            replay_lru_push_front(self, e);
            return OV_SIP_AUTH_REPLAY_ACCEPTED;
        }
    }

    /* Not in the table. If it can be a nonce whose count was evicted, a
     * request with it can be a replay: it is not recorded (it evicts
     * nobody), the client has to get a new nonce. */

    if (replay_maybe_evicted(self, nonce, now_sec) ||
        replay_maybe_former(self, nonce, now_sec))
        return OV_SIP_AUTH_REPLAY_STALE;

    /* Created before the window: its requests may have been recorded by an
     * entry which is gone */
    uint64_t created = 0;
    if (replay_nonce_created(nonce.start, nonce.length, &created) &&
        replay_expired(self, created, now_sec))
        return OV_SIP_AUTH_REPLAY_STALE;

    ReplayEntry *slot = NULL;
    if (self->used < self->capacity) {
        slot = &self->pool[self->used++];
    } else {
        slot = self->lru_tail;
        if (!slot)
            return OV_SIP_AUTH_REPLAY_REFUSED;
        replay_note_eviction(self, slot, now_sec);
        replay_lru_unlink(self, slot);
        replay_hash_unlink(self, slot);
    }

    memcpy(slot->nonce, nonce.start, nonce.length);
    slot->nonce_len = nonce.length;
    slot->last_nc = nonce_count;
    slot->last_seen_sec = now_sec;
    slot->in_use = true;

    slot->hash_next = self->buckets[b];
    self->buckets[b] = slot;
    replay_lru_push_front(self, slot);

    return OV_SIP_AUTH_REPLAY_ACCEPTED;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_auth_replay_check(ov_sip_auth_replay *self,
                              ov_memory_pointer nonce, uint32_t nonce_count,
                              uint64_t now_sec) {

    return OV_SIP_AUTH_REPLAY_ACCEPTED ==
           ov_sip_auth_replay_check_nonce(self, nonce, nonce_count, now_sec);
}

/*----------------------------------------------------------------------------*/

static bool pointer_is(ov_memory_pointer pointer, const char *string) {

    if (!pointer.start || !string)
        return false;

    size_t length = strlen(string);

    return (pointer.length == length) &&
           (0 == memcmp(pointer.start, string, length));
}

/*----------------------------------------------------------------------------*/

ov_sip_auth_verify_result
ov_sip_auth_verify_request(const ov_sip_auth_verify_config *config,
                           const ov_sip_auth_credentials *credentials) {

    if (!config || !credentials || !config->realm || !config->secret ||
        (0 == config->max_age_sec) || !config->replay || !config->method ||
        !config->password || !config->request_uri.start ||
        (0 == config->request_uri.length))
        return OV_SIP_AUTH_VERIFY_REFUSED;

    /* The credentials of another realm, or of another request */

    if (!pointer_is(credentials->realm, config->realm))
        return OV_SIP_AUTH_VERIFY_REFUSED;

    if (!credentials->uri.start ||
        (credentials->uri.length != config->request_uri.length) ||
        (0 != memcmp(credentials->uri.start, config->request_uri.start,
                     config->request_uri.length)))
        return OV_SIP_AUTH_VERIFY_REFUSED;

    if (config->require_qop && (OV_SIP_AUTH_QOP_NONE == credentials->qop))
        return OV_SIP_AUTH_VERIFY_REFUSED;

    ov_sip_auth_nonce_state nonce = ov_sip_auth_nonce_check(
        config->secret, config->secret_len, credentials->nonce,
        config->now_sec, config->max_age_sec);

    if (OV_SIP_AUTH_NONCE_INVALID == nonce)
        return OV_SIP_AUTH_VERIFY_REFUSED;

    /* (the algorithm, then the response) */

    if (!ov_sip_auth_credentials_verify_offered(
            credentials, config->weakest_offered, config->username,
            config->password, config->method, config->body))
        return OV_SIP_AUTH_VERIFY_REFUSED;

    /* Right, but with an old nonce: the client asks again with a new one
     * without asking its user (RFC 7616 3.3) */

    if (OV_SIP_AUTH_NONCE_VALID != nonce)
        return OV_SIP_AUTH_VERIFY_STALE;

    /* Without qop there is no count: such a response may be sent again as
     * long as its nonce lives (see require_qop) */

    if (OV_SIP_AUTH_QOP_NONE == credentials->qop)
        return OV_SIP_AUTH_VERIFY_ACCEPTED;

    switch (ov_sip_auth_replay_check_nonce(config->replay, credentials->nonce,
                                           credentials->nonce_count,
                                           config->now_sec)) {

    case OV_SIP_AUTH_REPLAY_ACCEPTED:
        return OV_SIP_AUTH_VERIFY_ACCEPTED;

    case OV_SIP_AUTH_REPLAY_STALE:
        return OV_SIP_AUTH_VERIFY_STALE;

    default:
        return OV_SIP_AUTH_VERIFY_REFUSED;
    }
}
