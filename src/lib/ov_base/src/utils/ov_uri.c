/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_uri.c
        @author         Markus Töpfer

        @date           2020-01-03

        @ingroup        ov_uri

        @brief          Implementation of


        ------------------------------------------------------------------------
*/
#include <inttypes.h>
#include "../../include/ov_uri.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <limits.h>
#include <strings.h>

#include "../../include/ov_data_function.h"
#include "../../include/ov_memory_pointer.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #PRIVATE
 *
 *      ------------------------------------------------------------------------
 */

static bool chars_are_percent_encoded(const char *buffer, size_t size) {

    if (!buffer || size < 3)
        return false;

    if (buffer[0] != '%')
        return false;

    if (!isxdigit((unsigned char)buffer[1]))
        return false;

    if (!isxdigit((unsigned char)buffer[2]))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool char_is_unreserved(char byte) {

    // ALPHA NUMMERIC
    if (isalnum((unsigned char)byte))
        return true;

    switch (byte) {

    case '-':
    case '.':
    case '_':
    case '~':
        return true;
    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool char_is_reserved_general_delimiter(char byte) {

    switch (byte) {

    case ':':
    case '/':
    case '?':
    case '#':
    case '[':
    case ']':
    case '@':
        return true;
    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool char_is_reserved_sub_delimiter(char byte) {

    switch (byte) {

    case '!':
    case '$':
    case '&':
    case '\'':
    case '(':
    case ')':
    case '*':
    case '+':
    case ',':
    case ';':
    case '=':
        return true;
    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool char_is_reserved(char byte) {

    if (char_is_reserved_general_delimiter(byte))
        return true;

    if (char_is_reserved_sub_delimiter(byte))
        return true;

    return false;
}
/*----------------------------------------------------------------------------*/

static bool chars_are_allowed(const char *buffer, size_t length) {

    if (!buffer || length < 1)
        return false;

    for (size_t i = 0; i < length; i++) {

        if (buffer[i] == '%') {

            if ((length - i) < 3)
                return false;

            if (!chars_are_percent_encoded(buffer + i, 3))
                return false;

            i = i + 2;

        } else {

            if (!char_is_reserved(buffer[i]))
                if (!char_is_unreserved(buffer[i]))
                    return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool char_is_scheme(char byte) {

    switch (byte) {

    case '+':
    case '-':
    case '.':
        return true;
    default:
        break;
    }

    if (isalnum((unsigned char)byte))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_scheme(const char *buffer, size_t length) {

    if (!buffer || length < 1)
        return false;

    if (!isalpha((unsigned char)buffer[0]))
        return false;

    for (size_t i = 0; i < length; i++) {

        if (!char_is_scheme(buffer[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_user(const char *buffer, size_t length) {

    if (!buffer || length < 1)
        return false;

    for (size_t i = 0; i < length; i++) {

        if (buffer[i] == '%') {

            if ((length - i) < 3)
                return false;

            if (!chars_are_percent_encoded(buffer + i, 3))
                return false;

            i = i + 2;
            continue;
        }

        if (buffer[i] == ':')
            continue;

        if (char_is_unreserved(buffer[i]))
            continue;

        if (char_is_reserved_sub_delimiter(buffer[i]))
            continue;

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_ip(int type, const char *buffer, size_t length) {

    if (!buffer || length < 2)
        return false;

    if (type != AF_INET)
        if (type != AF_INET6)
            return false;

    /* No address is longer than INET6_ADDRSTRLEN: checked before the input
     * is copied, the array on the stack has a fixed size. */
    char terminated[INET6_ADDRSTRLEN + 1] = {0};

    if (length > INET6_ADDRSTRLEN)
        return false;

    struct sockaddr_storage sa;
    int r = 0;

    memcpy(terminated, buffer, length);

    r = inet_pton(type, terminated, &sa);
    if (r != 1)
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_ip_future(const char *buffer, size_t length) {

    if (!buffer || length < 4)
        return false;

    if (tolower((unsigned char)buffer[0]) != 'v')
        return false;

    size_t i = 1;
    while ((i < length) && isxdigit((unsigned char)buffer[i]))
        i++;

    // RFC 3986 Section 3.2.2: "v" 1*HEXDIG "." 1*( unreserved / sub-delims / ":" )
    if ((i < 2) || (i >= length) || (buffer[i] != '.') || (i + 1 >= length))
        return false;

    for (i = i + 1; i < length; i++) {

        if (buffer[i] == ':')
            continue;

        if (char_is_unreserved(buffer[i]))
            continue;

        if (char_is_reserved_sub_delimiter(buffer[i]))
            continue;

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_ip_literal(const char *buffer, size_t length) {

    if (!buffer || length < 4)
        return false;

    if (buffer[0] != '[')
        return false;

    if (buffer[length - 1] != ']')
        return false;

    if (chars_are_ip(AF_INET6, buffer + 1, length - 2))
        return true;

    if (chars_are_ip_future(buffer + 1, length - 2))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_reg_name(const char *buffer, size_t length) {

    if (!buffer)
        return false;

    if (length == 0)
        return true;

    for (size_t i = 0; i < length; i++) {

        if (buffer[i] == '%') {

            // % and two digits: i + 2 is the last index read
            if (length < (i + 3))
                return false;

            if (!chars_are_percent_encoded(buffer + i, 3))
                return false;

            i += 2;

        } else {

            if (!char_is_unreserved(buffer[i]))
                if (!char_is_reserved_sub_delimiter(buffer[i]))
                    return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_host(const char *buffer, size_t length) {

    if (!buffer || length < 1)
        return false;

    if (chars_are_ip_literal(buffer, length))
        return true;

    if (chars_are_ip(AF_INET, buffer, length))
        return true;

    if (chars_are_reg_name(buffer, length))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool chars_are_path_chars(const char *buffer, size_t length,
                                 bool colon) {

    if (!buffer || length < 1)
        return false;

    for (size_t i = 0; i < length; i++) {

        if (buffer[i] == '%') {

            if (!chars_are_percent_encoded(buffer + i, length - i))
                return false;

            i += 2;

            continue;
        }

        switch (buffer[i]) {

        case ':':
            if (!colon) {
                return false;
            } else {
                continue;
            }

        case '@':
            continue;
        default:
            break;
        }

        if (char_is_unreserved(buffer[i]))
            continue;

        if (char_is_reserved_sub_delimiter(buffer[i]))
            continue;

        return false;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #Masking
 *
 *      ------------------------------------------------------------------------
 */

static bool mask_scheme(const char *start, size_t length, char **item,
                        size_t *len, char **next) {

    if (!start || !item || !next || !len)
        goto error;

    char *ptr = memchr(start, ':', length);
    if (!ptr) {

        *item = (char *)start;
        *next = (char *)start;
        *len = 0;
        return true;
    }

    if (!chars_are_scheme(start, ((size_t)(ptr - start)))) {

        *item = (char *)start;
        *next = (char *)start;
        *len = 0;
        return true;
    }

    *item = (char *)start;
    *next = ptr + 1;
    *len = (size_t)(ptr - start);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static const char *next_major_delimiter(const char *start, size_t length);

/*----------------------------------------------------------------------------*/

static bool mask_user(const char *start, size_t length, char **item,
                      size_t *len, char **next) {

    if (!start || !item || !next || !len)
        goto error;

    /* The user ends with the first @ of the authority, which ends with
     * the first / ? or #. Not the whole rest of the URI is searched: an @
     * within path or query does not make the part in front of it a user. */

    const char *end = next_major_delimiter(start, length);
    if (end)
        length = (size_t)(end - start);

    char *ptr = memchr(start, '@', length);

    if (!ptr) {

        *item = (char *)start;
        *next = (char *)start;
        *len = 0;

        return true;
    }

    if (!chars_are_user(start, ((size_t)(ptr - start))))
        goto error;

    *item = (char *)start;
    *next = ptr + 1;
    *len = (size_t)(ptr - start);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static const char *next_general_delimiter(const char *start, size_t length) {

    if (!start)
        goto error;

    for (size_t i = 0; i < length; i++) {

        if (char_is_reserved_general_delimiter(start[i]))
            return start + i;
    }

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static const char *next_major_delimiter(const char *start, size_t length) {

    if (!start)
        goto error;

    for (size_t i = 0; i < length; i++) {

        switch (start[i]) {

        case '/':
        case '?':
        case '#':
            return start + i;
        default:
            break;
        }
    }

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool mask_host(const char *start, size_t length, char **item,
                      size_t *len, char **next) {

    if (!start || !item || !next || !len)
        goto error;

    if (0 == length) {

        *item = (char *)start;
        *next = (char *)start;
        *len = 0;

        return true;
    }

    *item = NULL;
    *next = NULL;
    *len = 0;

    char *ptr = NULL;

    /*
     * host          = IP-literal / IPv4address / reg-name
     *
     * IP-literal    = "[" ( IPv6address / IPvFuture  ) "]"
     *
     * IPvFuture     = "v" 1*HEXDIG "." 1*( unreserved / sub-delims / ":" )
     *
     * IPv6address   =                            6( h16 ":" ) ls32
     *               /                       "::" 5( h16 ":" ) ls32
     *               / [               h16 ] "::" 4( h16 ":" ) ls32
     *               / [ *1( h16 ":" ) h16 ] "::" 3( h16 ":" ) ls32
     *               / [ *2( h16 ":" ) h16 ] "::" 2( h16 ":" ) ls32
     *               / [ *3( h16 ":" ) h16 ] "::"    h16 ":"   ls32
     *               / [ *4( h16 ":" ) h16 ] "::"              ls32
     *               / [ *5( h16 ":" ) h16 ] "::"              h16
     *               / [ *6( h16 ":" ) h16 ] "::"
     * h16           = 1*4HEXDIG
     * ls32          = ( h16 ":" h16 ) / IPv4address
     * IPv4address   = dec-octet "." dec-octet "." dec-octet "." dec-octet
     * reg-name      = *( unreserved / pct-encoded / sub-delims )
     *
     */

    switch (start[0]) {

    case '[':

        ptr = memchr(start, ']', length);
        if (!ptr)
            goto error;
        ptr++;

        *len = (size_t)(ptr - start);
        *next = ptr;

        if (!chars_are_ip_literal(start, *len))
            goto error;

        break;

    /* IPvFuture ("v" HEXDIG "." ...) is an IP-literal and only valid
     * within brackets, handled above. A host starting with v is a
     * reg-name here (http://vocs.de/). */

    default:

        ptr = (char *)next_general_delimiter(start, length);

        if (ptr) {

            *len = (size_t)(ptr - start);
            *next = ptr;

        } else {

            *len = length;
            *next = (char *)start + length;
        }

        if ((!chars_are_ip(AF_INET, start, *len)) &&
            (!chars_are_reg_name(start, *len)))
            goto error;

        break;
    }

    *item = (char *)start;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool mask_port(const char *start, size_t length, char **item,
                      size_t *len, char **next, ov_uri *uri) {

    if (!start || !item || !len || !next)
        goto error;

    /*
     *      no port string contained?
     */

    if (0 == length) {

        *item = (char *)start;
        *next = (char *)start;
        *len = 0;

        return true;
    }

    if (start[0] != ':') {

        *item = (char *)start;
        *next = (char *)start;
        *len = 0;

        return true;
    }

    /*
     *      check port string (RFC 3986 Section 3.2.3: port = *DIGIT)
     */

    int64_t number = 0;
    size_t digits = 1;

    while ((digits < length) && isdigit((unsigned char)start[digits])) {

        number = (number * 10) + (start[digits] - '0');

        if (number > 65535)
            goto error;

        digits++;
    }

    *item = (char *)start + 1;
    *next = (char *)start + digits;
    *len = digits - 1;

    if (uri)
        uri->port = (uint32_t)number;

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #checks
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static bool check_with_delimiter(const char *start, size_t length, char **next,
                                 char delimiter, bool colon) {

    if (!start || !next || !delimiter)
        goto error;

    char *ptr = (char *)start;
    char *nxt = NULL;

    /* A path ends with the first ? or #: slashes of query and fragment
     * are not the ones of the path. */

    if ('/' == delimiter) {

        for (size_t i = 0; i < length; i++) {

            if (('?' == start[i]) || ('#' == start[i])) {
                length = i;
                break;
            }
        }
    }

    /*
     *      Verify all segments up to last delimiter.
     */

    do {
        nxt = memchr(ptr, delimiter, length - ((size_t)(ptr - start)));

        if (nxt) {

            if ((nxt > ptr) &&
                !chars_are_path_chars(ptr, ((size_t)(nxt - ptr)), colon))
                goto error;

            ptr = nxt + 1;
            colon = true;
        }

    } while (nxt);

    /*
     *      Verify last segment/item
     */

    nxt = (char *)next_major_delimiter(ptr, length - ((size_t)(ptr - start)));

    if (!nxt) {

        if ((ssize_t)length > (ptr - start))
            if (!chars_are_path_chars(ptr, length - ((size_t)(ptr - start)), colon))
                goto error;

        *next = (char *)start + length;

    } else {

        if (nxt != ptr)
            if (!chars_are_path_chars(ptr, (size_t)(nxt - ptr), colon))
                goto error;

        *next = nxt;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_query_or_fragment(const char *start, size_t length,
                                    char **next, bool fragment) {

    /* query    = *( pchar / "/" / "?" )
     * fragment = *( pchar / "/" / "?" )
     *
     * A query ends with the first #, a fragment with the URI. Both were
     * checked as path segments, which refused / within a query and / or ?
     * within a fragment. */

    if (!start || !next)
        goto error;

    size_t i = 0;

    for (i = 0; i < length; i++) {

        switch (start[i]) {

        case '#':

            if (fragment)
                goto error;

            goto done;

        case '/':
        case '?':
        case ':':
        case '@':
            continue;

        case '%':

            if (!chars_are_percent_encoded(start + i, length - i))
                goto error;

            i += 2;
            continue;
        default:
            break;
        }

        if (char_is_unreserved(start[i]))
            continue;

        if (char_is_reserved_sub_delimiter(start[i]))
            continue;

        goto error;
    }

done:
    *next = (char *)start + i;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_path(const char *start, size_t length, char **next,
                       bool colon) {

    return check_with_delimiter(start, length, next, '/', colon);
}

/*----------------------------------------------------------------------------*/

static bool set_component(char **component, const char *start, size_t length) {

    /* Fails if the copy fails: a uri without one of its components is a
     * different uri ("http://host/path" without the host is "http:/path").
     * Whatever an attempt before left is replaced. */

    char *copy = strndup(start, length);
    if (!copy)
        return false;

    free(*component);
    *component = copy;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool scheme_has_uri_parameters(const char *scheme);

/*----------------------------------------------------------------------------*/

static bool check_sip_parameters(const char *start, size_t length,
                                 char **next) {

    /* RFC 3261 25.1:
     *
     * uri-parameters   = *( ";" uri-parameter )
     * other-param      = pname [ "=" pvalue ]
     * paramchar        = param-unreserved / unreserved / escaped
     * param-unreserved = "[" / "]" / "/" / ":" / "&" / "+" / "$"
     *
     * Not checked as the segments of a RFC 3986 path, which has no "["
     * and "]": "sip:h;maddr=[::1]" is valid. What a path allows is accepted
     * too (backward compatible), but for the "@".
     * The parameters end with the headers ("?"), a fragment or the
     * string. */

    if (!start || !next)
        goto error;

    size_t i = 0;

    for (i = 0; i < length; i++) {

        switch (start[i]) {

        case '?':
        case '#':
            goto done;

        case '[':
        case ']':
        case '/':
        case ':':
            continue;

        /* "@" is no paramchar and ends the userinfo of the uri: the host
         * "h" with the parameters ";x=a@b" was written and read again as
         * the user "h;x=a". It has to be escaped ("%40"). */

        case '%':

            if (!chars_are_percent_encoded(start + i, length - i))
                goto error;

            i += 2;
            continue;

        default:
            break;
        }

        if (char_is_unreserved(start[i]))
            continue;

        if (char_is_reserved_sub_delimiter(start[i]))
            continue;

        goto error;
    }

done:
    *next = (char *)start + i;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_path_absolute(const char *start, size_t length, char **next,
                                ov_uri *uri) {

    if (!start || !next || length < 1)
        goto error;

    /* path-absolute   ; begins with "/" but not "//" */

    if (start[0] != '/')
        goto error;

    // "/" only: there is no second byte to look at
    if ((length > 1) && (start[1] == '/'))
        goto error;

    if (!check_path(start + 1, length - 1, next, true))
        goto error;

    if (uri && !set_component(&uri->path, start, ((size_t)(*next - start))))
        goto error;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_with_authority(const char *start, size_t length, char **next,
                                 ov_uri *uri) {

    // a host of one byte ("sip:h") is a host
    if (!start || !next || length < 1)
        goto error;

    size_t len = 0;
    char *ptr = NULL;
    char *nxt = (char *)start;

    if (!mask_user(nxt, length - ((size_t)(nxt - start)), &ptr, &len, &nxt))
        goto error;

    if (uri && (len > 0) && !set_component(&uri->user, ptr, len))
        goto error;

    if (!mask_host(nxt, length - ((size_t)(nxt - start)), &ptr, &len, &nxt))
        goto error;

    /* RFC 3261 19.1.1: sip:user@host:port;uri-parameters?headers. A ";"
     * is a character of a reg-name, but the parameters are no part of the
     * host ("h;transport=tcp"), and behind a port they keep user and host.
     * The host of a sip uri ends with the first ";", the parameters are
     * kept as the path. */

    const bool parameters = uri && scheme_has_uri_parameters(uri->scheme);

    if (parameters && (len > 0) && ('[' != ptr[0])) {

        const char *semicolon = memchr(ptr, ';', len);

        if (semicolon) {
            len = (size_t)(semicolon - ptr);
            nxt = (char *)semicolon;
        }
    }

    if (uri && (len > 0) && !set_component(&uri->host, ptr, len))
        goto error;

    const bool colon = (nxt < start + length) && (':' == nxt[0]);

    if (!mask_port(nxt, length - ((size_t)(nxt - start)), &ptr, &len, &nxt, uri))
        goto error;

    // RFC 3261 25.1: port = 1*DIGIT, "sip:h:" has none
    if (parameters && colon && (0 == len))
        goto error;

    *next = nxt;

    if ((ssize_t)length == (nxt - start))
        return true;

    // parameters come behind a host, and with sip and sips only
    if ((';' == nxt[0]) && (!parameters || !uri->host))
        goto error;

    switch (nxt[0]) {

    case '?':
    case '#':
        /* path empty */
        return true;
    case ';':
        // the parameters of a sip uri up to its headers ("?")
        if (!check_sip_parameters(nxt + 1, length - ((size_t)(nxt + 1 - start)),
                                  next))
            goto error;
        if (uri && !set_component(&uri->path, nxt, (size_t)(*next - nxt)))
            goto error;
        return true;
    case '/':
        /* RFC 3986 path-abempty = *( "/" segment ) */
        if (!check_path(nxt + 1, length - ((size_t)(nxt + 1 - start)), next, true))
            goto error;
        if (uri && !set_component(&uri->path, nxt, (size_t)(*next - nxt)))
            goto error;
        return true;
    default:
        break;
    }

    goto error;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool scheme_has_uri_parameters(const char *scheme) {

    // RFC 3261 19.1.1, see check_with_authority

    return scheme &&
           ((0 == strcasecmp(scheme, "sip")) || (0 == strcasecmp(scheme, "sips")));
}

/*----------------------------------------------------------------------------*/

static bool scheme_has_direct_authority(const char *scheme) {

    /* RFC 3986 knows an authority only behind "//". The uris of these
     * schemes are [user@]host[:port] without "//" (RFC 3261 19.1.1,
     * RFC 6068 addr-spec), their callers expect user, host and port. */

    static const char *const schemes[] = {"sip", "sips", "mailto"};

    if (!scheme)
        return false;

    for (size_t i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++) {

        if (0 == strcasecmp(scheme, schemes[i]))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_path_rootless(const char *start, size_t length, char **next,
                                ov_uri *uri) {

    if (!start || !next || length < 1)
        goto error;

    /* path-rootless   ; begins with a segment */

    if (start[0] == '/')
        goto error;

    /* Only the schemes which are defined that way read a rootless path as
     * an authority. Else "tel:123" gets the host "123", "urn:isbn:123" the
     * host "isbn" with the port 123, and both are written with a "//" they
     * never had. */

    if (uri && scheme_has_direct_authority(uri->scheme)) {

        if (check_with_authority(start, length, next, uri))
            return true;

        /* A sip uri is user, host and port (RFC 3261 25.1), there is no
         * other form of it: "sip:h:99999;lr" and "sip:a@;lr" are invalid,
         * not a path with the host NULL. */

        if (scheme_has_uri_parameters(uri->scheme))
            goto error;

        // no authority, so nothing of one
        uri->user = ov_data_pointer_free(uri->user);
        uri->host = ov_data_pointer_free(uri->host);
        uri->path = ov_data_pointer_free(uri->path);
        uri->port = 0;
    }

    if (!check_path(start, length, next, true))
        goto error;

    // path-empty in front of a fragment ("scheme:#f") is no path
    if (uri && (*next > start) &&
        !set_component(&uri->path, start, ((size_t)(*next - start))))
        goto error;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_path_no_scheme(const char *start, size_t length, char **next,
                                 ov_uri *uri) {

    if (!start || !next || length < 1)
        goto error;

    /* path-noscheme   ; begins with a non-colon segment */

    if (start[0] == '/')
        goto error;
    if (!check_path(start, length, next, false))
        goto error;

    if (uri && !set_component(&uri->path, start, ((size_t)(*next - start))))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_path_with_authority(const char *start, size_t length,
                                      char **next, ov_uri *uri) {

    if (!start || !next || length < 2)
        goto error;

    if (start[0] != '/')
        goto error;
    if (start[1] != '/')
        goto error;

    /* Written without the "//" (see ov_uri_to_string), so the same must be
     * valid: "sip://;x" has no host ";x", as "sip:;x" has not. */
    if (uri && scheme_has_uri_parameters(uri->scheme))
        return check_with_authority(start + 2, length - 2, next, uri);

    size_t len = 0;
    char *ptr = NULL;
    char *nxt = (char *)start + 2;

    if (!mask_user(nxt, length - ((size_t)(nxt - start)), &ptr, &len, &nxt))
        goto error;

    if (uri && (len > 0) && !set_component(&uri->user, ptr, len))
        goto error;

    if (!mask_host(nxt, length - ((size_t)(nxt - start)), &ptr, &len, &nxt))
        goto error;

    if (uri && (len > 0) && !set_component(&uri->host, ptr, len))
        goto error;

    if (!mask_port(nxt, length - ((size_t)(nxt - start)), &ptr, &len, &nxt, uri))
        goto error;

    *next = nxt;

    if ((ssize_t)length == (nxt - start))
        return true;

    switch (nxt[0]) {

    case '?':
    case '#':
        /* path empty */
        return true;
    case '/':
        /* RFC 3986 path-abempty = *( "/" segment ) */
        if (!check_path(nxt + 1, length - ((size_t)(nxt + 1 - start)), next, true))
            goto error;
        if (uri && !set_component(&uri->path, nxt, (size_t)(*next - nxt)))
            goto error;
        return true;
    default:
        break;
    }

    goto error;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_hierarchical_path(const char *start, size_t length,
                                    char **next, ov_uri *uri) {

    if (!start || !next)
        goto error;

    /*
     *      hier-part     = "//" authority path-abempty
     *                      / path-absolute
     *                      / path-rootless
     *                      / path-empty
     *
     */

    if (0 == length)
        return true;

    switch (start[0]) {

    case '/':

        if (check_path_absolute(start, length, next, uri))
            return true;

        return check_path_with_authority(start, length, next, uri);

    case '?':
        return true;

    default:
        return check_path_rootless(start, length, next, uri);
    }
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_relative_path(const char *start, size_t length, char **next,
                                ov_uri *uri) {

    if (!start || !next)
        goto error;

    /*
     *      relative-part = "//" authority path-abempty
     *                      / path-absolute
     *                      / path-noscheme
     *                      / path-empty
     *
     */

    if (0 == length)
        return true;

    switch (start[0]) {

    case '/':

        if (check_path_absolute(start, length, next, uri))
            return true;

        return check_path_with_authority(start, length, next, uri);

    case '?':
    case '#':
        return true;

    default:
        return check_path_no_scheme(start, length, next, uri);
    }
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #PUBLIC
 *
 *      ------------------------------------------------------------------------
 */

static bool ov_uri_clear(ov_uri *uri) {

    if (!uri)
        return false;

    uri->scheme = ov_data_pointer_free(uri->scheme);
    uri->path = ov_data_pointer_free(uri->path);
    uri->user = ov_data_pointer_free(uri->user);
    uri->host = ov_data_pointer_free(uri->host);
    uri->query = ov_data_pointer_free(uri->query);
    uri->fragment = ov_data_pointer_free(uri->fragment);
    uri->port = 0;

    return true;
}

/*----------------------------------------------------------------------------*/

ov_uri *ov_uri_free(ov_uri *uri) {

    if (!ov_uri_clear(uri))
        return uri;
    free(uri);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      VALIDATION FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_uri_string_is_valid(const char *string, size_t length) {

    if (ov_uri_string_is_absolute(string, length))
        return true;

    return ov_uri_string_is_reference(string, length);
}

/*----------------------------------------------------------------------------*/

static bool sip_uri_has_host(const ov_uri *uri) {

    /* "sip:", "sip:a@", "sip:?subject=x" and "sip:/h" are valid in the
     * grammar of RFC 3986 (path-empty, path-absolute) and no sip uri
     * without a host. Without an uri the scheme is not known. */

    if (!uri || !scheme_has_uri_parameters(uri->scheme))
        return true;

    return NULL != uri->host;
}

/*----------------------------------------------------------------------------*/

static bool parse_uri_string_absolute(const char *start, size_t length,
                                      ov_uri *uri) {

    if (!start || (0 == length))
        goto error;

    /* absolute-URI  = scheme ":" hier-part [ "?" query ] */

    if (!chars_are_allowed(start, length))
        goto error;

    char *ptr = NULL;
    char *next = NULL;
    size_t len = 0;

    if (!mask_scheme(start, length, &ptr, &len, &next))
        goto error;

    if (0 == len)
        goto error;

    if (uri && !set_component(&uri->scheme, ptr, len))
        goto error;

    if (!check_hierarchical_path(next, (length - ((size_t)(next - start))), &next, uri))
        goto error;

    if (!sip_uri_has_host(uri))
        goto error;

    if ((ssize_t)length == next - start)
        return true;

    if (*next != '?')
        goto error;

    char *query = next;
    next++;

    if (!check_query_or_fragment(next, length - ((size_t)(next - start)), &next, false))
        goto error;

    if (uri && !set_component(&uri->query, query, (size_t)(next - query)))
        goto error;

    if ((ssize_t)length == next - start)
        return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_uri_string_is_absolute(const char *start, size_t length) {

    /* Parsed into a local uri: what is valid depends on the scheme
     * (check_path_rootless), which is only known with an uri. */

    ov_uri uri = {0};
    bool result = parse_uri_string_absolute(start, length, &uri);
    ov_uri_clear(&uri);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool parse_uri_string_reference(const char *start, size_t length,
                                       ov_uri *uri) {

    if (!start || (0 == length))
        goto error;

    if (!chars_are_allowed(start, length))
        goto error;

    char *ptr = NULL;
    char *next = NULL;
    size_t len = 0;

    if (!mask_scheme(start, length, &ptr, &len, &next))
        goto error;

    if (uri && (len > 0) && !set_component(&uri->scheme, ptr, len))
        goto error;

    if (len > 0) {
        if (!check_hierarchical_path(next, (length - ((size_t)(next - start))), &next,
                                     uri))
            goto error;

        if (!sip_uri_has_host(uri))
            goto error;
    } else {
        if (!check_relative_path(next, (length - ((size_t)(next - start))), &next, uri))
            goto error;
    }

    if ((ssize_t)length == next - start)
        return true;

    if (*next == '?') {

        char *query = next;

        next++;
        if (!check_query_or_fragment(next, length - ((size_t)(next - start)), &next,
                                     false))
            goto error;

        if (uri && !set_component(&uri->query, query, (size_t)(next - query)))
            goto error;

        if ((ssize_t)length == next - start)
            return true;
    }

    if (*next != '#')
        goto error;

    char *fragment = next;

    next++;

    if (!check_query_or_fragment(next, length - ((size_t)(next - start)), &next, true))
        goto error;

    if (uri &&
        !set_component(&uri->fragment, fragment, (size_t)(next - fragment)))
        goto error;

    if ((ssize_t)length == next - start)
        return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_uri_string_is_reference(const char *start, size_t length) {

    // see ov_uri_string_is_absolute
    ov_uri uri = {0};
    bool result = parse_uri_string_reference(start, length, &uri);
    ov_uri_clear(&uri);
    return result;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      DE / ENCODING (copy based)
 *
 *      ------------------------------------------------------------------------
 */

ov_uri *ov_uri_from_string(const char *string, size_t length) {

    ov_uri *uri = NULL;
    if (!string || (0 == length))
        goto error;

    uri = calloc(1, sizeof(ov_uri));
    if (!uri)
        goto error;

    if (parse_uri_string_absolute(string, length, uri))
        return uri;

    ov_uri_clear(uri);

    if (parse_uri_string_reference(string, length, uri))
        return uri;
error:
    uri = ov_uri_free(uri);
    return NULL;
}

/*----------------------------------------------------------------------------*/

size_t ov_uri_string_length(const ov_uri *uri) {

    if (!uri)
        goto error;

    size_t len = 0;
    size_t length = 0;

    char *next = NULL;

    if (uri->scheme) {

        len = strlen(uri->scheme);

        if (!chars_are_scheme(uri->scheme, len))
            goto error;

        length += len + 1;
    }

    const bool explicit_authority = uri->host || uri->user || (0 != uri->port);
    const bool empty_authority_for_path =
        !explicit_authority && uri->path && ('/' == uri->path[0]) &&
        ('/' == uri->path[1]);
    const bool has_authority = explicit_authority || empty_authority_for_path;

    // counted even where ov_uri_to_string writes none, the length is a bound
    if (has_authority)
        length += 2;

    if (uri->user) {

        len = strlen(uri->user);

        if (!chars_are_user(uri->user, len))
            goto error;

        length += len + 1;
    }

    if (uri->host) {

        len = strlen(uri->host);

        if (!chars_are_host(uri->host, len))
            goto error;

        length += len;
    }

    if (0 != uri->port) {

        // ":65535", a bigger number needs more than the 6 bytes counted
        if (uri->port > 65535)
            goto error;

        length += 6;
    }

    if (uri->path) {

        len = strlen(uri->path);

        /* The path is checked: its characters, and that it starts with
         * "/" behind an authority. One with a space or a line break is
         * refused, not written as it is. */

        if (len > 0) {

            // or the parameters of a sip uri, see check_with_authority
            const bool parameters = (';' == uri->path[0]) && uri->host &&
                                    scheme_has_uri_parameters(uri->scheme);

            if (explicit_authority && ('/' != uri->path[0]) && !parameters)
                goto error;

            // as in check_path_absolute: the segments behind the "/"
            const size_t root = ('/' == uri->path[0]) ? 1 : 0;
            const bool allow_colon =
                (NULL != uri->scheme) || has_authority || (0 != root);

            if (parameters) {

                // len > 0, the ";" is the first byte
                if (!check_sip_parameters(uri->path + 1, len - 1, &next) ||
                    (next != uri->path + len))
                    goto error;

            } else if ((len > root) &&
                       (!check_path(uri->path + root, len - root, &next,
                                    allow_colon) ||
                        (next != uri->path + len)))
                goto error;
        }

        length += len;
    }

    if (uri->query) {

        if (uri->query[0] != '?')
            goto error;
        len = strlen(uri->query);

        if (!check_query_or_fragment(uri->query + 1, len - 1, &next, false) ||
            (next != uri->query + len))
            goto error;

        length += len;
    }

    if (uri->fragment) {

        if (uri->fragment[0] != '#')
            goto error;
        len = strlen(uri->fragment);

        if (!check_query_or_fragment(uri->fragment + 1, len - 1, &next, true) ||
            (next != uri->fragment + len))
            goto error;

        length += len;
    }

    return length + 1;
error:
    return 0;
}

/*----------------------------------------------------------------------------*/

char *ov_uri_to_string(const ov_uri *uri) {

    char *out = NULL;
    if (!uri)
        goto error;

    int len = 0;
    size_t length = ov_uri_string_length(uri);
    if (0 == length)
        goto error;

    out = calloc(length, sizeof(char));
    if (!out)
        goto error;

    char *ptr = out;
    size_t rem = length;

    if (uri->scheme) {

        len = snprintf(ptr, rem, "%s:", uri->scheme);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    /* "sip:alice@example.com", not "sip://alice@example.com": the
     * schemes with an authority without "//" are written as read. */

    const bool explicit_authority = uri->user || uri->host || (uri->port > 0);

    const bool write_authority =
        (explicit_authority && !scheme_has_direct_authority(uri->scheme)) ||
        (!explicit_authority && uri->path && ('/' == uri->path[0]) &&
         ('/' == uri->path[1]));

    if (write_authority) {

        len = snprintf(ptr, rem, "//");

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    if (uri->user) {

        len = snprintf(ptr, rem, "%s@", uri->user);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    if (uri->host) {

        len = snprintf(ptr, rem, "%s", uri->host);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    if (0 != uri->port) {

        len = snprintf(ptr, rem, ":%" PRIu32, uri->port);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    if (uri->path && (0 != uri->path[0])) {

        len = snprintf(ptr, rem, "%s", uri->path);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    if (uri->query) {

        len = snprintf(ptr, rem, "%s", uri->query);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    if (uri->fragment) {

        len = snprintf(ptr, rem, "%s", uri->fragment);

        if ((len <= 0) || ((size_t)len >= rem))
            goto error;
        ptr += len;
        rem -= (size_t)len;
    }

    return out;
error:
    out = ov_data_pointer_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_uri_path_remove_dot_segments(const char *in, char *out) {

    /* ".." removes the segment written last, wherever it is ("/abc/../x"
     * is "/x"). out is always terminated, and never written beyond its size
     * of PATH_MAX, whatever the length of in. */

    if (!in || !out)
        goto error;

    size_t size = strlen(in);
    if (size == 0)
        goto error;

    size_t used = 0;  // bytes written to out
    size_t level = 0; // segments written to out

    const char *ptr = in;
    const char *end = in + size;

    if ('/' == *ptr) {
        out[used++] = '/';
        ptr++;
    }

    while (ptr < end) {

        const char *del = memchr(ptr, '/', (unsigned long)(end - ptr));
        size_t len = del ? (size_t)(del - ptr) : (size_t)(end - ptr);

        if (0 == len) {

            /* Ignore empty path e.g. // */

        } else if ((1 == len) && ('.' == ptr[0])) {

            /* Ignore ./ */

        } else if ((2 == len) && ('.' == ptr[0]) && ('.' == ptr[1])) {

            if (0 == level)
                goto error;

            /* Remove the segment written last: out ends with "segment/",
             * drop the slash and everything up to the slash before. */

            used--;

            while ((used > 0) && ('/' != out[used - 1]))
                used--;

            level--;

        } else {

            // segment, delimiter (if any) and terminator
            if (used + len + (del ? 1 : 0) + 1 > PATH_MAX)
                goto error;

            memcpy(out + used, ptr, len);
            used += len;

            /* add delimiter to out, but not behind the last segment
             * e.g. index.html */

            if (del) {
                out[used++] = '/';
                level++;
            }
        }

        if (!del)
            break;

        ptr = del + 1;
    }

    if (used >= PATH_MAX)
        goto error;

    out[used] = 0;

    return true;
error:
    if (out)
        out[0] = 0;
    return false;
}