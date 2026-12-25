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
        @file           ov_sip_header.c
        @author         Markus Töpfer

        @date           2026-12-10

        Parser for SIP URIs and the values of the SIP header fields
        (RFC 3261 section 19, 20, 25), lookup of header by long and compact
        name.

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_header.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

#include <ov_base/ov_random.h>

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

static bool is_token_char(uint8_t c) {

    /* token = 1*(alphanum / "-" / "." / "!" / "%" / "*" / "_" / "+" / "`"
     *            / "'" / "~" ) */

    if (isalnum(c))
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

static bool is_token(const uint8_t *start, size_t length) {

    if (!start || (0 == length))
        return false;

    for (size_t i = 0; i < length; i++) {

        if (!is_token_char(start[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *skip_lws(const uint8_t *ptr, const uint8_t *end) {

    while ((ptr < end) && is_lws(*ptr))
        ptr++;

    return ptr;
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer trim(const uint8_t *start, const uint8_t *end) {

    start = skip_lws(start, end);

    while ((end > start) && is_lws(end[-1]))
        end--;

    return (ov_memory_pointer){.start = start, .length = (size_t)(end - start)};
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

/* All escapes ("%" HEX HEX) within the bytes are complete */
static bool escapes_valid(const uint8_t *start, size_t length) {

    for (size_t i = 0; i < length; i++) {

        if ('%' != start[i])
            continue;

        if ((length - i < 3) || (hex_value(start[i + 1]) < 0) ||
            (hex_value(start[i + 2]) < 0))
            return false;

        i += 2;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Quoted string which starts at ptr ('"'), returns the position behind the
 * closing quote or NULL if it does not end. */
static const uint8_t *skip_quoted(const uint8_t *ptr, const uint8_t *end) {

    if ((ptr >= end) || ('"' != *ptr))
        return NULL;

    ptr++;

    while (ptr < end) {

        if ('\\' == *ptr) {

            /* quoted-pair, the escaped byte MUST be there */

            if (end - ptr < 2)
                return NULL;

            ptr += 2;
            continue;
        }

        if ('"' == *ptr)
            return ptr + 1;

        ptr++;
    }

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      MEMORY POINTER HELPER
 *
 *      ------------------------------------------------------------------------
 */

bool ov_sip_pointer_equals(ov_memory_pointer ptr, const char *string) {

    if (!ptr.start || !string)
        return false;

    size_t len = strlen(string);

    if (len != ptr.length)
        return false;

    return 0 == memcmp(ptr.start, string, len);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_pointer_equals_nocase(ov_memory_pointer ptr, const char *string) {

    if (!ptr.start || !string)
        return false;

    size_t len = strlen(string);

    if (len != ptr.length)
        return false;

    return 0 == strncasecmp((const char *)ptr.start, string, len);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_pointer_match(ov_memory_pointer a, ov_memory_pointer b) {

    if (!a.start || !b.start || (a.length != b.length))
        return false;

    return 0 == memcmp(a.start, b.start, a.length);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_pointer_match_nocase(ov_memory_pointer a, ov_memory_pointer b) {

    if (!a.start || !b.start || (a.length != b.length))
        return false;

    return 0 ==
           strncasecmp((const char *)a.start, (const char *)b.start, a.length);
}

/*----------------------------------------------------------------------------*/

char *ov_sip_pointer_dup(ov_memory_pointer ptr) {

    if (!ptr.start || (ptr.length == SIZE_MAX))
        return NULL;

    char *out = calloc(1, ptr.length + 1);
    if (!out)
        return NULL;

    memcpy(out, ptr.start, ptr.length);
    return out;
}

/*----------------------------------------------------------------------------*/

ov_memory_pointer ov_sip_pointer_from_string(const char *string) {

    if (!string)
        return (ov_memory_pointer){0};

    return (ov_memory_pointer){.start = (const uint8_t *)string,
                               .length = strlen(string)};
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PARAMETER
 *
 *      ------------------------------------------------------------------------
 */

const ov_sip_param *ov_sip_params_get(const ov_sip_params *params,
                                      const char *name) {

    if (!params || !name)
        return NULL;

    for (size_t i = 0; (i < params->count) && (i < OV_SIP_PARAMS_MAX); i++) {

        if (ov_sip_pointer_equals_nocase(params->item[i].name, name))
            return &params->item[i];
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/*
 *      Parameters of a header value: *( SEMI generic-param )
 *
 *      generic-param  =  token [ EQUAL gen-value ]
 *      gen-value      =  token / host / quoted-string
 *
 *      All of [ptr, end) MUST be parameters (or whitespace).
 */
static bool parse_header_params(const uint8_t *ptr, const uint8_t *end,
                                ov_sip_params *out) {

    out->count = 0;

    while (true) {

        ptr = skip_lws(ptr, end);

        if (ptr == end)
            return true;

        if (';' != *ptr)
            return false;

        ptr = skip_lws(ptr + 1, end);

        const uint8_t *name = ptr;

        while ((ptr < end) && is_token_char(*ptr))
            ptr++;

        if (ptr == name)
            return false;

        if (out->count >= OV_SIP_PARAMS_MAX)
            return false;

        ov_sip_param *param = &out->item[out->count];

        *param = (ov_sip_param){
            .name = {.start = name, .length = (size_t)(ptr - name)},
        };

        ptr = skip_lws(ptr, end);

        if ((ptr < end) && ('=' == *ptr)) {

            ptr = skip_lws(ptr + 1, end);

            if ((ptr < end) && ('"' == *ptr)) {

                const uint8_t *stop = skip_quoted(ptr, end);
                if (!stop)
                    return false;

                param->value.start = ptr + 1;
                param->value.length = (size_t)((stop - 1) - (ptr + 1));
                ptr = stop;

            } else {

                /* token or host (which may be an IPv6 reference) */

                const uint8_t *value = ptr;

                while ((ptr < end) && !is_lws(*ptr) && (';' != *ptr)) {

                    if (!is_token_char(*ptr) && ('[' != *ptr) &&
                        (']' != *ptr) && (':' != *ptr))
                        return false;

                    ptr++;
                }

                if (ptr == value)
                    return false;

                param->value.start = value;
                param->value.length = (size_t)(ptr - value);
            }
        }

        out->count++;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      URI
 *
 *      ------------------------------------------------------------------------
 */

static bool is_unreserved(uint8_t c) {

    /* unreserved = alphanum / mark
     * mark = "-" / "_" / "." / "!" / "~" / "*" / "'" / "(" / ")" */

    if (isalnum(c))
        return true;

    switch (c) {

    case '-':
    case '_':
    case '.':
    case '!':
    case '~':
    case '*':
    case '\'':
    case '(':
    case ')':
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool is_user(const uint8_t *start, size_t length, bool password) {

    /* user     = 1*( unreserved / escaped / user-unreserved )
     * user-unreserved = "&" / "=" / "+" / "$" / "," / ";" / "?" / "/"
     * password = *( unreserved / escaped / "&" / "=" / "+" / "$" / "," ) */

    if (!password && (0 == length))
        return false;

    if (!escapes_valid(start, length))
        return false;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        if (is_unreserved(c) || ('%' == c))
            continue;

        switch (c) {

        case '&':
        case '=':
        case '+':
        case '$':
        case ',':
            continue;

        case ';':
        case '?':
        case '/':
            if (!password)
                continue;
            return false;

        default:
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_uri_param_part(const uint8_t *start, size_t length) {

    /* paramchar = param-unreserved / unreserved / escaped
     * param-unreserved = "[" / "]" / "/" / ":" / "&" / "+" / "$" */

    if (0 == length)
        return false;

    if (!escapes_valid(start, length))
        return false;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        if (is_unreserved(c) || ('%' == c))
            continue;

        switch (c) {

        case '[':
        case ']':
        case '/':
        case ':':
        case '&':
        case '+':
        case '$':
            continue;

        default:
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_uri_headers(const uint8_t *start, size_t length) {

    /* headers = "?" header *( "&" header )
     * header  = hname "=" hvalue
     * hname   = 1*( hnv-unreserved / unreserved / escaped )
     * hvalue  = *( hnv-unreserved / unreserved / escaped )
     * hnv-unreserved = "[" / "]" / "/" / "?" / ":" / "+" / "$" */

    if (0 == length)
        return false;

    if (!escapes_valid(start, length))
        return false;

    size_t name_len = 0;
    bool in_value = false;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        if ('&' == c) {

            if (!in_value)
                return false;

            in_value = false;
            name_len = 0;
            continue;
        }

        if (('=' == c) && !in_value) {

            if (0 == name_len)
                return false;

            in_value = true;
            continue;
        }

        if (!is_unreserved(c) && ('%' != c)) {

            switch (c) {

            case '[':
            case ']':
            case '/':
            case '?':
            case ':':
            case '+':
            case '$':
                break;

            default:
                return false;
            }
        }

        if (!in_value)
            name_len++;
    }

    return in_value;
}

/*----------------------------------------------------------------------------*/

static bool is_hostname(const uint8_t *start, size_t length) {

    /* hostname = *( domainlabel "." ) toplabel [ "." ]
     * IPv4address is of the same characters. Labels do not start or end
     * with a hyphen and are not empty. */

    if ((0 == length) || (length > 255))
        return false;

    size_t label = 0;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        if ('.' == c) {

            if ((0 == label) || ('-' == start[i - 1]))
                return false;

            label = 0;
            continue;
        }

        if (!isalnum(c) && ('-' != c))
            return false;

        if (('-' == c) && (0 == label))
            return false;

        label++;

        if (label > 63)
            return false;
    }

    /* one trailing dot is fine, a trailing hyphen is not */

    if ('-' == start[length - 1])
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_ipv6(const uint8_t *start, size_t length) {

    /* The characters of an IPv6address (with an IPv4 tail), the address
     * itself is checked by whoever resolves it. */

    if ((length < 2) || (length > 45))
        return false;

    bool colon = false;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        if (':' == c) {
            colon = true;
            continue;
        }

        if ((hex_value(c) < 0) && ('.' != c))
            return false;
    }

    return colon;
}

/*----------------------------------------------------------------------------*/

/* host [ ":" port ] at [ptr, end), all of it */
static bool parse_hostport(const uint8_t *ptr, const uint8_t *end,
                           bool lws_at_colon, ov_memory_pointer *host,
                           bool *ipv6, uint16_t *port) {

    *host = (ov_memory_pointer){0};
    *ipv6 = false;
    *port = 0;

    if (ptr >= end)
        return false;

    const uint8_t *stop = NULL;

    if ('[' == *ptr) {

        stop = memchr(ptr, ']', (size_t)(end - ptr));
        if (!stop)
            return false;

        host->start = ptr + 1;
        host->length = (size_t)(stop - (ptr + 1));

        if (!is_ipv6(host->start, host->length))
            return false;

        *ipv6 = true;
        stop++;

    } else {

        stop = ptr;

        while ((stop < end) && (':' != *stop) && !is_lws(*stop))
            stop++;

        host->start = ptr;
        host->length = (size_t)(stop - ptr);

        if (!is_hostname(host->start, host->length))
            return false;
    }

    if (lws_at_colon)
        stop = skip_lws(stop, end);

    if (stop == end)
        return true;

    if (':' != *stop)
        return false;

    stop++;

    if (lws_at_colon)
        stop = skip_lws(stop, end);

    if (stop == end)
        return false;

    uint32_t number = 0;

    for (; stop < end; stop++) {

        if (!isdigit(*stop))
            return false;

        number = number * 10 + (*stop - '0');

        if (number > 65535)
            return false;
    }

    if (0 == number)
        return false;

    *port = (uint16_t)number;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool escaped_equal(ov_memory_pointer a, ov_memory_pointer b,
                          bool nocase);

/*----------------------------------------------------------------------------*/

bool ov_sip_uri_parse(ov_memory_pointer in, ov_sip_uri *out) {

    if (!in.start || (0 == in.length) || !out)
        return false;

    *out = (ov_sip_uri){0};

    const uint8_t *ptr = in.start;
    const uint8_t *end = in.start + in.length;

    /* scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) */

    const uint8_t *colon = memchr(ptr, ':', in.length);

    if (!colon || (colon == ptr) || !isalpha(*ptr))
        return false;

    for (const uint8_t *c = ptr; c < colon; c++) {

        if (!isalnum(*c) && ('+' != *c) && ('-' != *c) && ('.' != *c))
            return false;
    }

    out->scheme = (ov_memory_pointer){.start = ptr, .length = (size_t)(colon - ptr)};

    if (ov_sip_pointer_equals_nocase(out->scheme, "sip")) {

        out->sip = true;

    } else if (ov_sip_pointer_equals_nocase(out->scheme, "sips")) {

        out->sip = true;
        out->secure = true;

    } else {

        /* Some other absoluteURI: no whitespace, no control characters,
         * not empty. */

        if (colon + 1 == end)
            return false;

        for (const uint8_t *c = colon + 1; c < end; c++) {

            if ((*c <= 0x20) || (*c >= 0x7f) || ('<' == *c) || ('>' == *c) ||
                ('"' == *c))
                return false;
        }

        return true;
    }

    ptr = colon + 1;

    /* [ userinfo "@" ] : "@" is no character of any other part */

    const uint8_t *at = memchr(ptr, '@', (size_t)(end - ptr));

    if (at) {

        const uint8_t *pw = memchr(ptr, ':', (size_t)(at - ptr));

        if (pw) {

            out->password =
                (ov_memory_pointer){.start = pw + 1, .length = (size_t)(at - (pw + 1))};

            if (!is_user(out->password.start, out->password.length, true))
                goto error;

        } else {

            pw = at;
        }

        out->user = (ov_memory_pointer){.start = ptr, .length = (size_t)(pw - ptr)};

        if (!is_user(out->user.start, out->user.length, false))
            goto error;

        ptr = at + 1;
    }

    /* hostport */

    const uint8_t *stop = ptr;

    if ((stop < end) && ('[' == *stop)) {

        stop = memchr(stop, ']', (size_t)(end - stop));
        if (!stop)
            goto error;
    }

    while ((stop < end) && (';' != *stop) && ('?' != *stop))
        stop++;

    if (!parse_hostport(ptr, stop, false, &out->host, &out->ipv6, &out->port))
        goto error;

    ptr = stop;

    /* uri-parameters = *( ";" pname [ "=" pvalue ] ) */

    while ((ptr < end) && (';' == *ptr)) {

        ptr++;

        const uint8_t *name = ptr;

        while ((ptr < end) && (';' != *ptr) && ('?' != *ptr) && ('=' != *ptr))
            ptr++;

        if (!is_uri_param_part(name, (size_t)(ptr - name)))
            goto error;

        if (out->params.count >= OV_SIP_PARAMS_MAX)
            goto error;

        ov_sip_param *param = &out->params.item[out->params.count];

        *param = (ov_sip_param){
            .name = {.start = name, .length = (size_t)(ptr - name)},
        };

        if ((ptr < end) && ('=' == *ptr)) {

            ptr++;

            const uint8_t *value = ptr;

            while ((ptr < end) && (';' != *ptr) && ('?' != *ptr))
                ptr++;

            if (!is_uri_param_part(value, (size_t)(ptr - value)))
                goto error;

            param->value =
                (ov_memory_pointer){.start = value, .length = (size_t)(ptr - value)};
        }

        /* A parameter MUST NOT appear more than once (19.1.1), names
         * compared as ov_sip_uri_equal does: "%61" is "a" (19.1.4) */

        for (size_t i = 0; i < out->params.count; i++) {

            if (escaped_equal(out->params.item[i].name, param->name, true))
                goto error;
        }

        out->params.count++;
    }

    if (ptr == end)
        return true;

    if ('?' != *ptr)
        goto error;

    ptr++;

    out->headers = (ov_memory_pointer){.start = ptr, .length = (size_t)(end - ptr)};

    if (!is_uri_headers(out->headers.start, out->headers.length))
        goto error;

    return true;

error:
    *out = (ov_sip_uri){0};
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_uri_parse_string(const char *in, ov_sip_uri *out) {

    return ov_sip_uri_parse(ov_sip_pointer_from_string(in), out);
}

/*----------------------------------------------------------------------------*/

/* Next character of an escaped string, an escape of an unreserved
 * character is that character (19.1.4: "%61lice" is "alice", while an
 * escaped reserved character is not the character itself). */
static int next_unescaped(const uint8_t *start, size_t length, size_t *pos) {

    uint8_t c = start[*pos];

    if (('%' == c) && (length - *pos >= 3)) {

        int high = hex_value(start[*pos + 1]);
        int low = hex_value(start[*pos + 2]);

        if ((high >= 0) && (low >= 0)) {

            uint8_t decoded = (uint8_t)((high << 4) | low);

            if (is_unreserved(decoded)) {

                *pos += 3;
                return decoded;
            }

            /* an escaped reserved character: compared as escape, the
             * hex digits without case */

            *pos += 1;
            return '%';
        }
    }

    *pos += 1;
    return c;
}

/*----------------------------------------------------------------------------*/

static bool escaped_equal(ov_memory_pointer a, ov_memory_pointer b,
                          bool nocase) {

    if (!a.start || !b.start)
        return (a.length == 0) && (b.length == 0) &&
               ((NULL == a.start) == (NULL == b.start));

    size_t i = 0;
    size_t k = 0;

    bool hex_a = false;
    bool hex_b = false;
    int hex_left = 0;

    while ((i < a.length) && (k < b.length)) {

        int ca = next_unescaped(a.start, a.length, &i);
        int cb = next_unescaped(b.start, b.length, &k);

        /* the two hex digits behind an escape which is kept are
         * compared without case */

        bool ignore_case = nocase || (hex_left > 0);

        if (hex_left > 0)
            hex_left--;

        hex_a = ('%' == ca);
        hex_b = ('%' == cb);

        if (hex_a != hex_b)
            return false;

        if (hex_a)
            hex_left = 2;

        if (ignore_case) {
            ca = tolower(ca);
            cb = tolower(cb);
        }

        if (ca != cb)
            return false;
    }

    return (i == a.length) && (k == b.length);
}

/*----------------------------------------------------------------------------*/

static bool uri_param_equal(const ov_sip_param *a, const ov_sip_param *b) {

    if ((NULL == a->value.start) != (NULL == b->value.start))
        return false;

    if (!a->value.start)
        return true;

    return escaped_equal(a->value, b->value, true);
}

/*----------------------------------------------------------------------------*/

static const ov_sip_param *uri_param_find(const ov_sip_params *params,
                                          ov_memory_pointer name) {

    for (size_t i = 0; i < params->count; i++) {

        if (escaped_equal(params->item[i].name, name, true))
            return &params->item[i];
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool uri_params_equal(const ov_sip_params *a, const ov_sip_params *b) {

    /* Parameters which never match if they are in one URI only: user,
     * ttl, method, maddr and (by the examples of 19.1.4) transport.
     * Each other parameter in one URI only is ignored, a parameter in
     * both MUST match. */

    static const char *never_ignored[] = {"user", "ttl", "method", "maddr",
                                          "transport"};

    for (size_t i = 0; i < a->count; i++) {

        const ov_sip_param *other = uri_param_find(b, a->item[i].name);

        if (other) {

            if (!uri_param_equal(&a->item[i], other))
                return false;

            continue;
        }

        for (size_t n = 0; n < sizeof(never_ignored) / sizeof(char *); n++) {

            if (ov_sip_pointer_equals_nocase(a->item[i].name,
                                             never_ignored[n]))
                return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool uri_header_next(ov_memory_pointer headers, size_t *offset,
                            ov_memory_pointer *name,
                            ov_memory_pointer *value) {

    if (!headers.start || (*offset >= headers.length))
        return false;

    const uint8_t *ptr = headers.start + *offset;
    const uint8_t *end = headers.start + headers.length;

    const uint8_t *stop = memchr(ptr, '&', (size_t)(end - ptr));
    if (!stop)
        stop = end;

    const uint8_t *eq = memchr(ptr, '=', (size_t)(stop - ptr));
    if (!eq)
        return false;

    *name = (ov_memory_pointer){.start = ptr, .length = (size_t)(eq - ptr)};
    *value = (ov_memory_pointer){.start = eq + 1, .length = (size_t)(stop - (eq + 1))};

    *offset = (size_t)((stop - headers.start) + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool uri_headers_contained(ov_memory_pointer a, ov_memory_pointer b) {

    /* each header of a is a header of b */

    size_t offset_a = 0;
    ov_memory_pointer name_a = {0};
    ov_memory_pointer value_a = {0};

    while (uri_header_next(a, &offset_a, &name_a, &value_a)) {

        size_t offset_b = 0;
        ov_memory_pointer name_b = {0};
        ov_memory_pointer value_b = {0};

        bool found = false;

        while (uri_header_next(b, &offset_b, &name_b, &value_b)) {

            if (escaped_equal(name_a, name_b, true) &&
                escaped_equal(value_a, value_b, true)) {
                found = true;
                break;
            }
        }

        if (!found)
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_uri_equal(const ov_sip_uri *a, const ov_sip_uri *b) {

    if (!a || !b || !a->sip || !b->sip)
        return false;

    /* A SIP and a SIPS URI are never equivalent */

    if (a->secure != b->secure)
        return false;

    /* userinfo is case-sensitive, a URI without it does not match one
     * with it */

    if (!escaped_equal(a->user, b->user, false))
        return false;

    if (!escaped_equal(a->password, b->password, false))
        return false;

    if (!ov_sip_pointer_match_nocase(a->host, b->host))
        return false;

    /* A URI without port does not match one with the default port */

    if (a->port != b->port)
        return false;

    if (!uri_params_equal(&a->params, &b->params) ||
        !uri_params_equal(&b->params, &a->params))
        return false;

    /* Header components are never ignored */

    if (!uri_headers_contained(a->headers, b->headers) ||
        !uri_headers_contained(b->headers, a->headers))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

uint16_t ov_sip_uri_port(const ov_sip_uri *uri) {

    if (!uri)
        return 0;

    if (0 != uri->port)
        return uri->port;

    if (uri->secure)
        return 5061;

    const ov_sip_param *transport = ov_sip_params_get(&uri->params, "transport");

    if (transport && ov_sip_pointer_equals_nocase(transport->value, "tls"))
        return 5061;

    return 5060;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HEADER VALUES
 *
 *      ------------------------------------------------------------------------
 */

bool ov_sip_value_next(ov_memory_pointer value, size_t *offset,
                       ov_memory_pointer *item) {

    if (!value.start || !offset || !item)
        return false;

    const uint8_t *end = value.start + value.length;

    while (*offset < value.length) {

        const uint8_t *ptr = value.start + *offset;
        const uint8_t *start = ptr;

        bool brackets = false;

        while (ptr < end) {

            if ('"' == *ptr) {

                ptr = skip_quoted(ptr, end);
                if (!ptr)
                    return false;

                continue;
            }

            if ('<' == *ptr) {

                if (brackets)
                    return false;

                brackets = true;

            } else if ('>' == *ptr) {

                if (!brackets)
                    return false;

                brackets = false;

            } else if ((',' == *ptr) && !brackets) {

                break;
            }

            ptr++;
        }

        if (brackets)
            return false;

        *item = trim(start, ptr);

        /* behind the comma, or behind the value */
        *offset = (size_t)((ptr - value.start) + 1);

        /* an empty item ("a,,b" or a trailing comma) is skipped iteratively */

        if (item->length > 0)
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_address_parse(ov_memory_pointer value, ov_sip_address *out) {

    if (!value.start || !out)
        return false;

    *out = (ov_sip_address){0};

    const uint8_t *end = value.start + value.length;
    const uint8_t *ptr = skip_lws(value.start, end);

    if (ptr == end)
        return false;

    /* Contact: "*" */

    if ('*' == *ptr) {

        if (skip_lws(ptr + 1, end) != end)
            return false;

        out->wildcard = true;
        return true;
    }

    const uint8_t *open = NULL;

    if ('"' == *ptr) {

        /* quoted display name, the name-addr form is mandatory */

        const uint8_t *stop = skip_quoted(ptr, end);
        if (!stop)
            return false;

        out->display = (ov_memory_pointer){.start = ptr + 1,
                                           .length = (size_t)((stop - 1) - (ptr + 1))};

        open = skip_lws(stop, end);

        if ((open == end) || ('<' != *open))
            return false;

    } else {

        open = memchr(ptr, '<', (size_t)(end - ptr));

        if (open) {

            /* display name of tokens: *(token LWS) */

            out->display = trim(ptr, open);

            for (size_t i = 0; i < out->display.length; i++) {

                uint8_t c = out->display.start[i];

                if (!is_token_char(c) && !is_lws(c))
                    return false;
            }
        }
    }

    const uint8_t *params = NULL;

    if (open) {

        const uint8_t *close = memchr(open, '>', (size_t)(end - open));
        if (!close)
            return false;

        out->uri =
            (ov_memory_pointer){.start = open + 1, .length = (size_t)(close - (open + 1))};

        params = close + 1;

    } else {

        /* addr-spec without brackets: parameters behind the URI are
         * parameters of the header, the URI has none (20.10) */

        const uint8_t *stop = ptr;

        while ((stop < end) && (';' != *stop) && !is_lws(*stop))
            stop++;

        out->uri = (ov_memory_pointer){.start = ptr, .length = (size_t)(stop - ptr)};

        /* The URI MUST NOT contain a comma or question mark then */

        if (memchr(out->uri.start, ',', out->uri.length) ||
            memchr(out->uri.start, '?', out->uri.length))
            return false;

        params = stop;
    }

    ov_sip_uri uri = {0};

    if (!ov_sip_uri_parse(out->uri, &uri))
        return false;

    if (!parse_header_params(params, end, &out->params))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_via_parse(ov_memory_pointer value, ov_sip_via *out) {

    /* Via = sent-protocol LWS sent-by *( SEMI via-params )
     * sent-protocol = protocol-name SLASH protocol-version SLASH transport
     *
     * with whitespace around each slash. */

    if (!value.start || !out)
        return false;

    *out = (ov_sip_via){0};

    const uint8_t *end = value.start + value.length;
    const uint8_t *ptr = skip_lws(value.start, end);

    if ((end - ptr < 3) || (0 != strncasecmp((const char *)ptr, "SIP", 3)))
        return false;

    ptr = skip_lws(ptr + 3, end);

    if ((ptr == end) || ('/' != *ptr))
        return false;

    ptr = skip_lws(ptr + 1, end);

    if ((end - ptr < 3) || (0 != memcmp(ptr, "2.0", 3)))
        return false;

    ptr = skip_lws(ptr + 3, end);

    if ((ptr == end) || ('/' != *ptr))
        return false;

    ptr = skip_lws(ptr + 1, end);

    const uint8_t *transport = ptr;

    while ((ptr < end) && is_token_char(*ptr))
        ptr++;

    if (ptr == transport)
        return false;

    out->transport =
        (ov_memory_pointer){.start = transport, .length = (size_t)(ptr - transport)};

    /* at least one whitespace between transport and sent-by */

    if ((ptr == end) || !is_lws(*ptr))
        return false;

    ptr = skip_lws(ptr, end);

    /* sent-by up to the parameters */

    const uint8_t *stop = ptr;

    if ((stop < end) && ('[' == *stop)) {

        stop = memchr(stop, ']', (size_t)(end - stop));
        if (!stop)
            return false;
    }

    while ((stop < end) && (';' != *stop))
        stop++;

    ov_memory_pointer sent_by = trim(ptr, stop);

    if (!parse_hostport(sent_by.start, sent_by.start + sent_by.length, true,
                        &out->host, &out->ipv6, &out->port))
        return false;

    return parse_header_params(stop, end, &out->params);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_number_parse(ov_memory_pointer value, uint32_t *out) {

    if (!value.start || (0 == value.length) || !out)
        return false;

    uint64_t number = 0;

    for (size_t i = 0; i < value.length; i++) {

        if (!isdigit(value.start[i]))
            return false;

        number = number * 10 + (value.start[i] - '0');

        if (number > UINT32_MAX)
            return false;
    }

    *out = (uint32_t)number;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_cseq_parse(ov_memory_pointer value, ov_sip_cseq *out) {

    /* CSeq = 1*DIGIT LWS Method */

    if (!value.start || !out)
        return false;

    *out = (ov_sip_cseq){0};

    const uint8_t *end = value.start + value.length;
    const uint8_t *ptr = skip_lws(value.start, end);
    const uint8_t *digits = ptr;

    while ((ptr < end) && isdigit(*ptr))
        ptr++;

    uint32_t number = 0;

    if (!ov_sip_number_parse(
            (ov_memory_pointer){.start = digits, .length = (size_t)(ptr - digits)},
            &number))
        return false;

    /* The sequence number MUST be less than 2**31 (8.1.1.5) */

    if (number > INT32_MAX)
        return false;

    if ((ptr == end) || !is_lws(*ptr))
        return false;

    ov_memory_pointer method = trim(ptr, end);

    if (!is_token(method.start, method.length))
        return false;

    out->number = number;
    out->method = method;

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HEADER OF A MESSAGE
 *
 *      ------------------------------------------------------------------------
 */

struct compact_form {

    const char *name;
    const char *compact;
};

/* RFC 3261 7.3.3 and 20, with the compact forms of RFC 3265, 3515, 3892,
 * 4028, 4474 and 6665 */
static const struct compact_form compact_forms[] = {

    {"Call-ID", "i"},          {"Contact", "m"},
    {"Content-Encoding", "e"}, {"Content-Length", "l"},
    {"Content-Type", "c"},     {"From", "f"},
    {"Subject", "s"},          {"Supported", "k"},
    {"To", "t"},               {"Via", "v"},
    {"Event", "o"},            {"Allow-Events", "u"},
    {"Refer-To", "r"},         {"Referred-By", "b"},
    {"Session-Expires", "x"},  {"Identity", "y"},
    {"Identity-Info", "n"},
};

/*----------------------------------------------------------------------------*/

/* The long name for a name, which may be the compact or long one */
static const char *long_name(const char *name) {

    for (size_t i = 0; i < sizeof(compact_forms) / sizeof(compact_forms[0]);
         i++) {

        if (0 == strcasecmp(name, compact_forms[i].compact))
            return compact_forms[i].name;
    }

    return name;
}

/*----------------------------------------------------------------------------*/

static const char *compact_name(const char *name) {

    for (size_t i = 0; i < sizeof(compact_forms) / sizeof(compact_forms[0]);
         i++) {

        if (0 == strcasecmp(name, compact_forms[i].name))
            return compact_forms[i].compact;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_header_is(const ov_sip_header *header, const char *name) {

    if (!header || !header->name.start || !name)
        return false;

    name = long_name(name);

    if (ov_sip_pointer_equals_nocase(header->name, name))
        return true;

    const char *compact = compact_name(name);

    return compact && ov_sip_pointer_equals_nocase(header->name, compact);
}

/*----------------------------------------------------------------------------*/

const ov_sip_header *ov_sip_message_header_next(const ov_sip_message *msg,
                                                const char *name,
                                                size_t *index) {

    if (!msg || !name || !index)
        return NULL;

    for (size_t i = *index; i < msg->config.header.capacity; i++) {

        if (!msg->header[i].name.start)
            continue;

        if (ov_sip_header_is(&msg->header[i], name)) {
            *index = i + 1;
            return &msg->header[i];
        }
    }

    *index = msg->config.header.capacity;
    return NULL;
}

/*----------------------------------------------------------------------------*/

const ov_sip_header *ov_sip_message_header(const ov_sip_message *msg,
                                           const char *name) {

    size_t index = 0;
    return ov_sip_message_header_next(msg, name, &index);
}

/*----------------------------------------------------------------------------*/

size_t ov_sip_message_header_count(const ov_sip_message *msg,
                                   const char *name) {

    size_t index = 0;
    size_t count = 0;

    while (ov_sip_message_header_next(msg, name, &index))
        count++;

    return count;
}

/*----------------------------------------------------------------------------*/

/* The offset of an iterator which ended at a malformed value */
#define VALUE_ITERATOR_MALFORMED SIZE_MAX

bool ov_sip_message_value_next(const ov_sip_message *msg, const char *name,
                               ov_sip_value_iterator *iter,
                               ov_memory_pointer *item) {

    if (!msg || !name || !iter || !item)
        return false;

    // ended at a malformed line before
    if (VALUE_ITERATOR_MALFORMED == iter->offset)
        return false;

    while (true) {

        /* iter->line is the index of the line the offset belongs to,
         * the search for it starts at the line itself */

        size_t index = iter->line;

        const ov_sip_header *header =
            ov_sip_message_header_next(msg, name, &index);

        if (!header)
            return false;

        iter->line = index - 1;

        if (ov_sip_value_next(header->value, &iter->offset, item))
            return true;

        /* Malformed: offset left before the end. Not skipped - the next
         * line was taken for the first one (a top Via e.g.) */
        if (header->value.start && (iter->offset < header->value.length)) {
            iter->offset = VALUE_ITERATOR_MALFORMED;
            return false;
        }

        iter->line = index;
        iter->offset = 0;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_sip_value_iterator_malformed(const ov_sip_value_iterator *iter) {

    return iter && (VALUE_ITERATOR_MALFORMED == iter->offset);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_values_valid(const ov_sip_message *msg, const char *name) {

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    if (!msg || !name)
        return false;

    while (ov_sip_message_value_next(msg, name, &iter, &item)) {
    }

    return !ov_sip_value_iterator_malformed(&iter);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_is_response(const ov_sip_message *msg) {

    return msg && (0 != msg->status.code);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_method(const ov_sip_message *msg,
                           ov_memory_pointer *method) {

    if (!msg || !method)
        return false;

    if (!ov_sip_message_is_response(msg)) {

        if (!msg->request.method.start)
            return false;

        *method = msg->request.method;
        return true;
    }

    ov_sip_cseq cseq = {0};

    if (!ov_sip_message_get_cseq(msg, &cseq))
        return false;

    *method = cseq.method;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_method_is(const ov_sip_message *msg, const char *method) {

    ov_memory_pointer m = {0};

    /* Methods are case-sensitive */

    return ov_sip_message_method(msg, &m) && ov_sip_pointer_equals(m, method);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_via(const ov_sip_message *msg, ov_sip_via *out) {

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    if (!out || !ov_sip_message_value_next(msg, OV_SIP_VIA, &iter, &item))
        return false;

    return ov_sip_via_parse(item, out);
}

/*----------------------------------------------------------------------------*/

static const ov_sip_header *unique_header(const ov_sip_message *msg,
                                          const char *name) {

    size_t index = 0;

    const ov_sip_header *header = ov_sip_message_header_next(msg, name, &index);

    if (!header || ov_sip_message_header_next(msg, name, &index))
        return NULL;

    return header;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_from(const ov_sip_message *msg, ov_sip_address *out) {

    const ov_sip_header *header = unique_header(msg, OV_SIP_FROM);

    return header && out && ov_sip_address_parse(header->value, out) &&
           !out->wildcard;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_to(const ov_sip_message *msg, ov_sip_address *out) {

    const ov_sip_header *header = unique_header(msg, OV_SIP_TO);

    return header && out && ov_sip_address_parse(header->value, out) &&
           !out->wildcard;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_cseq(const ov_sip_message *msg, ov_sip_cseq *out) {

    const ov_sip_header *header = unique_header(msg, OV_SIP_CSEQ);

    return header && out && ov_sip_cseq_parse(header->value, out);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_call_id(const ov_sip_message *msg,
                                ov_memory_pointer *out) {

    /* callid = word [ "@" word ], without whitespace */

    const ov_sip_header *header = unique_header(msg, OV_SIP_CALL_ID);

    if (!header || !out || (0 == header->value.length))
        return false;

    for (size_t i = 0; i < header->value.length; i++) {

        uint8_t c = header->value.start[i];

        if ((c <= 0x20) || (c == 0x7f))
            return false;
    }

    *out = header->value;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_contact(const ov_sip_message *msg,
                                ov_sip_address *out) {

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    if (!out || !ov_sip_message_value_next(msg, OV_SIP_CONTACT, &iter, &item))
        return false;

    return ov_sip_address_parse(item, out);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_get_number(const ov_sip_message *msg, const char *name,
                               uint32_t *out) {

    const ov_sip_header *header = unique_header(msg, name);

    return header && out && ov_sip_number_parse(header->value, out);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_has_token(const ov_sip_message *msg, const char *name,
                              const char *token) {

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    if (!token)
        return false;

    while (ov_sip_message_value_next(msg, name, &iter, &item)) {

        if (ov_sip_pointer_equals_nocase(item, token))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_validate(const ov_sip_message *msg, uint16_t *code) {

    uint16_t status = 400;

    if (!msg)
        goto error;

    if ((2 != msg->version.major) || (0 != msg->version.minor)) {
        status = 505;
        goto error;
    }

    ov_sip_address from = {0};
    ov_sip_address to = {0};
    ov_sip_cseq cseq = {0};
    ov_sip_via via = {0};
    ov_memory_pointer call_id = {0};

    if (!ov_sip_message_get_from(msg, &from) ||
        !ov_sip_message_get_to(msg, &to) ||
        !ov_sip_message_get_cseq(msg, &cseq) ||
        !ov_sip_message_get_call_id(msg, &call_id) ||
        !ov_sip_message_get_via(msg, &via))
        goto error;

    /* Each Via of the message is to be valid, responses are routed
     * along them */

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    while (ov_sip_message_value_next(msg, OV_SIP_VIA, &iter, &item)) {

        if (!ov_sip_via_parse(item, &via))
            goto error;
    }

    /* No list with a malformed line (brackets or quotes which do not end):
     * it was skipped, the Via behind a malformed top one taken, a
     * Record-Route left out of the route set, a Require ignored */

    static const char *lists[] = {
        OV_SIP_VIA,     OV_SIP_ROUTE,         OV_SIP_RECORD_ROUTE,
        OV_SIP_CONTACT, OV_SIP_REQUIRE,       OV_SIP_PROXY_REQUIRE,
        OV_SIP_ALLOW,   OV_SIP_SUPPORTED,     OV_SIP_UNSUPPORTED,
    };

    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i) {

        if (!ov_sip_message_values_valid(msg, lists[i]))
            goto error;
    }

    /* The From of a RFC 3261 element has a tag (8.1.1.3). A request of a
     * RFC 2543 element may come without one, transactions and dialogs
     * take it as the empty tag (8.2.6.2, 12.1.1, 17.2.3). A response is
     * one to a request of ours, which always has its tag. A tag which is
     * there is never empty. */

    const ov_sip_param *tag = ov_sip_params_get(&from.params, "tag");

    if (tag && (!tag->value.start || (0 == tag->value.length)))
        goto error;

    if (!tag && ov_sip_message_is_response(msg))
        goto error;

    if (ov_sip_message_is_response(msg)) {

        if ((msg->status.code < 100) || (msg->status.code > 699))
            goto error;

    } else {

        /* The method of CSeq is the method of the request (8.1.1.5) */

        if (!ov_sip_pointer_match(cseq.method, msg->request.method))
            goto error;

        /* Max-Forwards is to be a number of 0 .. 255, if it is there.
         * A request without one is one of a RFC 2543 element. */

        if (ov_sip_message_header(msg, OV_SIP_MAX_FORWARDS)) {

            uint32_t hops = 0;

            if (!ov_sip_message_get_number(msg, OV_SIP_MAX_FORWARDS, &hops) ||
                (hops > 255))
                goto error;
        }
    }

    if (code)
        *code = 0;

    return true;

error:
    if (code)
        *code = status;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_random_token(char *out, size_t size, size_t length) {

    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";

    if (!out || (0 == length) || (size < length + 1))
        return false;

    for (size_t i = 0; i < length; i++) {

        out[i] = alphabet[ov_random_range(0, sizeof(alphabet) - 2)];
    }

    out[length] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_branch_create(char *out, size_t size) {

    const size_t cookie = strlen(OV_SIP_BRANCH_COOKIE);
    const size_t random = 24;

    if (!out || (size < cookie + random + 1))
        return false;

    /* With its terminator, which the token overwrites */
    memcpy(out, OV_SIP_BRANCH_COOKIE, cookie + 1);

    return ov_sip_random_token(out + cookie, size - cookie, random);
}
