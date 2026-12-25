/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
*/
#include "ov_io_internal.h"
#include <fcntl.h>
#include <netinet/in.h>
#include <unistd.h>

/* Hard cap for in-memory static HTTP GET / single Range responses to prevent
 * unbounded RAM amplification and event-loop stalls on large docroot files. */
#define OV_IO_HTTP_MAX_FILE_SIZE (16U * 1024U * 1024U)


/*
 *      ------------------------------------------------------------------------
 *
 *      HTTPS FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static int hex_value(char c) {

    if (('0' <= c) && (c <= '9')) return c - '0';
    if (('a' <= c) && (c <= 'f')) return c - 'a' + 10;
    if (('A' <= c) && (c <= 'F')) return c - 'A' + 10;
    return -1;
}

/* Percent decoding of the path, in place: a file with a space in its name was
 * never found. Before the dot segments are removed, they may be encoded too.
 *
 * @returns false for an encoding which is none, and for octets which are no
 * part of a file name ("/" and 0) */
static bool decode_path(char *path) {

    char *out = path;

    for (const char *in = path; 0 != *in; in++) {

        if ('%' != *in) {
            *out++ = *in;
            continue;
        }

        const int high = hex_value(in[1]);
        const int low = (0 > high) ? -1 : hex_value(in[2]);
        if (0 > low) return false;

        const char c = (char)(high * 16 + low);
        if ((0 == c) || ('/' == c)) return false;

        *out++ = c;
        in += 2;
    }

    *out = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Validate a normalized relative docroot path (leading slashes already
 * stripped). Rejects backslashes, interior empty segments, dot segments, and
 * hidden dotfiles/directories — except top-level ".well-known/" (RFC 8615)
 * when no subsequent segment inside it starts with '.'. */
static bool validate_cleaned_rel_path(const char *rel) {

    if (!rel)
        return false;

    const char *p = rel;
    size_t seg_idx = 0;

    while ('\0' != *p) {

        const char *slash = strchr(p, '/');
        size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);

        if (0 == seg_len) {
            if (slash && ('\0' != slash[1]))
                return false;
            break;
        }

        if (memchr(p, '\\', seg_len))
            return false;

        if ('.' == p[0]) {
            bool is_top_well_known = (0 == seg_idx) && (NULL != slash) &&
                                     (11 == seg_len) &&
                                     (0 == memcmp(p, ".well-known", 11));
            if (!is_top_well_known)
                return false;
        }

        seg_idx++;
        if (!slash)
            break;
        p = slash + 1;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool clean_rel_path(const ov_http_message *msg, size_t len, char *out) {

    ov_uri *uri = NULL;

    if (!msg || !out || (len < PATH_MAX))
        goto error;

    out[0] = 0;

    uri = ov_uri_from_string((char *)msg->request.uri.start,
                             msg->request.uri.length);

    /* Reject proxy-style absolute-form / authority URIs and invalid encoding */
    if (!uri || !uri->path || uri->scheme || uri->host ||
        !decode_path(uri->path))
        goto error;

    char cleaned_path[PATH_MAX + 1] = {0};
    if (!ov_uri_path_remove_dot_segments(uri->path, cleaned_path))
        goto error;

    const char *rel = cleaned_path + strspn(cleaned_path, "/");
    if (!validate_cleaned_rel_path(rel))
        goto error;

    size_t rel_len = strlen(rel);
    if (rel_len >= len)
        goto error;

    memcpy(out, rel, rel_len + 1);

    uri = ov_uri_free(uri);
    return true;
error:
    uri = ov_uri_free(uri);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Safely open a regular file inside the connection's document root using
 * component-wise openat() with O_NOFOLLOW on every interior and leaf segment.
 * Eliminates realpath()+stat()+open() TOCTOU races, blocks both escaping and
 * internal symlinks, and uses O_NONBLOCK + fstat(S_ISREG) to avoid blocking
 * on FIFOs or device nodes. */
static bool open_docroot_file(Connection *conn, const ov_http_message *msg,
                              int *out_fd, struct stat *out_st, char *out_name,
                              size_t out_name_size) {

    int cur_fd = -1;
    int fd = -1;

    if (!conn || !msg || !out_fd || !out_st || !out_name || (out_name_size < 2))
        return false;

    *out_fd = -1;
    memset(out_st, 0, sizeof(*out_st));
    out_name[0] = 0;

    ov_domain *domain = ov_io_get_domain(conn->io, conn->domain);
    if (!domain || ('\0' == domain->config.path[0]))
        return false;

    char rel[PATH_MAX] = {0};
    if (!clean_rel_path(msg, sizeof(rel), rel))
        return false;

    size_t root_len = strlen(domain->config.path);
    while ((0 < root_len) && ('/' == domain->config.path[root_len - 1]))
        root_len--;

    size_t rel_len = strlen(rel);
    bool want_index = (0 == rel_len) || ('/' == rel[rel_len - 1]);
    size_t extra_index = want_index ? (sizeof("index.html") - 1) : 0;

    if (root_len + 1 + rel_len + extra_index >= PATH_MAX)
        return false;

    cur_fd = open(domain->config.path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (cur_fd < 0)
        return false;

    const char *leaf = "index.html";
    const char *p = rel;

    while ('\0' != *p) {

        const char *slash = strchr(p, '/');
        if (!slash) {
            leaf = p;
            break;
        }

        size_t seg_len = (size_t)(slash - p);
        if ((0 == seg_len) || (seg_len >= PATH_MAX))
            goto error;

        char seg[PATH_MAX] = {0};
        memcpy(seg, p, seg_len);
        seg[seg_len] = 0;

        int next_fd =
            openat(cur_fd, seg, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(cur_fd);
        cur_fd = next_fd;
        if (cur_fd < 0)
            goto error;

        p = slash + 1;
    }

    size_t leaf_len = strlen(leaf);
    if ((0 == leaf_len) || (leaf_len >= out_name_size))
        goto error;

    fd = openat(cur_fd, leaf, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    close(cur_fd);
    cur_fd = -1;
    if (fd < 0)
        goto error;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) || (st.st_size < 0))
        goto error;

    memcpy(out_name, leaf, leaf_len + 1);
    *out_fd = fd;
    *out_st = st;
    return true;

error:
    if (cur_fd >= 0)
        close(cur_fd);
    if (fd >= 0)
        close(fd);
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL const char *extract_file_extension(const char *path) {

    if (!path)
        return NULL;

    const char *slash = strrchr(path, '/');
    const char *base = slash ? (slash + 1) : path;
    const char *dot = strrchr(base, '.');
    if (!dot || (dot[1] == '\0'))
        return NULL;

    return dot + 1;
}

/*----------------------------------------------------------------------------*/

/* Parse digits at *ptr, a number too big becomes SIZE_MAX.
 *
 * @returns false if there is no digit */
static bool parse_range_number(const uint8_t **ptr, const uint8_t *end,
                               size_t *out) {

    const uint8_t *start = *ptr;
    size_t number = 0;

    while ((*ptr < end) && (**ptr >= '0') && (**ptr <= '9')) {

        size_t digit = (size_t)(**ptr - '0');

        if (number > (SIZE_MAX - digit) / 10)
            number = SIZE_MAX;
        else
            number = number * 10 + digit;

        (*ptr)++;
    }

    *out = number;
    return *ptr != start;
}

/*----------------------------------------------------------------------------*/

/* Parse the Range header of a file of size bytes (RFC 9110 14.1.2): first-last,
 * first- and -suffix. A range which is invalid or not supported (other units,
 * more than one range) is to be ignored. */
OV_IO_INTERNAL RangeState parse_range(const ov_http_header *range, size_t size,
                              size_t *from, size_t *last) {

    if (!range || !range->value.start || !from || !last)
        return RANGE_IGNORE;

    const uint8_t *ptr = range->value.start;
    const uint8_t *end = ptr + range->value.length;

    if ((range->value.length < 6) || (0 != memcmp(ptr, "bytes=", 6)))
        return RANGE_IGNORE;

    ptr += 6;

    size_t first = 0;
    size_t second = 0;

    bool has_first = parse_range_number(&ptr, end, &first);

    if ((ptr >= end) || (*ptr != '-'))
        return RANGE_IGNORE;

    ptr++;

    bool has_second = parse_range_number(&ptr, end, &second);

    if ((ptr != end) || (!has_first && !has_second))
        return RANGE_IGNORE;

    if (!has_first) {

        // the last bytes of the file

        if ((0 == second) || (0 == size))
            return RANGE_UNSATISFIABLE;

        *from = (second >= size) ? 0 : size - second;
        *last = size - 1;
        return RANGE_VALID;
    }

    if (has_second && (second < first))
        return RANGE_IGNORE;

    if (first >= size)
        return RANGE_UNSATISFIABLE;

    *from = first;
    *last = (has_second && (second < size)) ? second : size - 1;
    return RANGE_VALID;
}

/*----------------------------------------------------------------------------*/

static bool extract_authority_host(const uint8_t *start, size_t len,
                                   char *out, size_t out_size,
                                   uint16_t *out_port,
                                   bool *is_ip_literal);
static bool host_header_matches_domain(const Connection *conn,
                                       const ov_http_header *host);

static bool csp_host_safe(const char *host) {

    if (!host || (0 == host[0]))
        return false;

    for (const char *c = host; *c; c++) {
        uint8_t b = (uint8_t)*c;
        if ((b <= 0x20) || (b >= 0x7f) || (';' == b) || ('\'' == b) ||
            ('"' == b) || (',' == b) || ('*' == b) || ('/' == b) ||
            ('\\' == b) || ('@' == b) || ('?' == b) || ('#' == b))
            return false;
    }

    return true;
}

static bool add_security_headers(ov_http_message *response,
                                 const Connection *conn,
                                 const ov_http_message *msg) {

    char ws_origin[PATH_MAX + 32] = {0};
    /* (each https:// one with its wss:// one as well) */
    char others[2 * OV_DOMAIN_CSP_ORIGINS_MAX * (OV_DOMAIN_CSP_ORIGIN_MAX + 1) +
                1] = {0};
    char csp[PATH_MAX + 2 * sizeof(others) + 320] = {0};

    /* the other servers the pages use (validated as config was read) */
    ov_domain *domain = (conn && (0 != conn->domain[0]))
                            ? ov_io_get_domain(conn->io, conn->domain)
                            : NULL;

    for (size_t i = 0, used = 0; domain && (i < OV_DOMAIN_CSP_ORIGINS_MAX);
         i++) {

        const char *listed = domain->config.csp.origin[i];
        if (0 == listed[0]) break;

        int n = snprintf(others + used, sizeof(others) - used, " %s", listed);
        if ((n < 0) || ((size_t)n >= sizeof(others) - used)) break;
        used += (size_t)n;

        /* connect-src https://x does not allow wss://x (CSP3 scheme
         * matching): the pages of a backup server, listed as https:// as the
         * Origin check wants it, connect to its WebSocket */
        if (0 == strncasecmp(listed, "https://", 8)) {
            n = snprintf(others + used, sizeof(others) - used, " wss://%s",
                         listed + 8);
            if ((n < 0) || ((size_t)n >= sizeof(others) - used)) break;
            used += (size_t)n;
        }
    }

    /* A request which was not parsed (e.g. too large) is none but for its
     * config and version: it has no magic byte, and no memory for header */
    if (conn && msg && (OV_HTTP_MESSAGE_MAGIC_BYTE == msg->magic_byte)) {

        const ov_http_header *host = ov_http_header_get_unique(
            msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);
        char host_name[PATH_MAX] = {0};
        uint16_t port = 443;
        bool is_ip = false;

        if (host && host_header_matches_domain(conn, host) &&
            extract_authority_host(host->value.start, host->value.length,
                                   host_name, sizeof(host_name), &port,
                                   &is_ip) &&
            csp_host_safe(host_name)) {

            bool is_v6 = (NULL != strchr(host_name, ':'));
            int n = 0;

            if (is_v6) {
                n = (443 == port)
                        ? snprintf(ws_origin, sizeof(ws_origin), " wss://[%s]",
                                   host_name)
                        : snprintf(ws_origin, sizeof(ws_origin),
                                   " wss://[%s]:%u", host_name,
                                   (unsigned)port);
            } else {
                n = (443 == port)
                        ? snprintf(ws_origin, sizeof(ws_origin), " wss://%s",
                                   host_name)
                        : snprintf(ws_origin, sizeof(ws_origin),
                                   " wss://%s:%u", host_name, (unsigned)port);
            }

            if ((n < 0) || ((size_t)n >= sizeof(ws_origin)))
                ws_origin[0] = 0;
        }
    }

    int n = snprintf(
        csp, sizeof(csp),
        "default-src 'self'; script-src 'self'; style-src 'self'; "
        "connect-src 'self'%s%s; media-src 'self'%s; img-src 'self' data:; "
        "object-src 'none'; base-uri 'self'; form-action 'self'; "
        "frame-ancestors 'none'",
        ws_origin, others, others);

    if ((n < 0) || ((size_t)n >= sizeof(csp)))
        return false;

    const char *hsts = (domain && domain->config.hsts.no_subdomains)
                           ? "max-age=63072000"
                           : "max-age=63072000; includeSubDomains";

    return ov_http_message_add_header_string(
               response, "Strict-Transport-Security", hsts) &&
           ov_http_message_add_header_string(
               response, "X-Content-Type-Options", "nosniff") &&
           ov_http_message_add_header_string(
               response, "X-Frame-Options", "DENY") &&
           ov_http_message_add_header_string(
               response, "Referrer-Policy", "no-referrer") &&
           ov_http_message_add_header_string(
               response, "Permissions-Policy",
               "geolocation=(), payment=(), usb=()") &&
           ov_http_message_add_header_string(
               response, "Content-Security-Policy", csp);
}

/*----------------------------------------------------------------------------*/

static bool answer_range_unsatisfiable(Connection *conn,
                                       const ov_http_message *msg,
                                       size_t file_size) {

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    bool result = false;
    char content_range[64] = {0};

    snprintf(content_range, sizeof(content_range), "bytes */%zu", file_size);

    ov_http_message *response = ov_http_create_status_string(
        msg->config, msg->version, 416, OV_HTTP_RANGE_NOT_SATISFIABLE);

    if (ov_http_message_add_header_string(response, "server",
                                          conn->io->config.name) &&
        ov_http_message_set_date(response) &&
        ov_http_message_set_content_length(response, 0) &&
        ov_http_message_add_header_string(response, OV_HTTP_KEY_CONTENT_RANGE,
                                          content_range) &&
        add_security_headers(response, conn, msg) &&
        ov_http_message_close_header(response))
        result = ov_io_send(
            conn->io, conn->socket,
            (ov_memory_pointer){.start = response->buffer->start,
                                .length = response->buffer->length});

    response = ov_http_message_free(response);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool read_fd_slice(int fd, size_t offset, size_t len, uint8_t **out) {

    if ((fd < 0) || !out || (len > OV_IO_HTTP_MAX_FILE_SIZE))
        return false;

    *out = NULL;
    if (0 == len)
        return true;

    uint8_t *buf = calloc(len, sizeof(uint8_t));
    if (!buf)
        return false;

    size_t done = 0;
    while (done < len) {
        ssize_t n =
            pread(fd, buf + done, len - done, (off_t)offset + (off_t)done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            free(buf);
            return false;
        }
        if (0 == n) {
            free(buf);
            return false;
        }
        done += (size_t)n;
    }

    *out = buf;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool answer_status_empty(Connection *conn, const ov_http_message *msg,
                                uint16_t code, const char *phrase) {

    OV_ASSERT(conn);
    OV_ASSERT(msg);
    OV_ASSERT(phrase);

    bool result = false;

    ov_http_message *response = ov_http_create_status_string(
        msg->config, msg->version, code, phrase);

    if (ov_http_message_add_header_string(response, "server",
                                          conn->io->config.name) &&
        ov_http_message_set_date(response) &&
        ov_http_message_set_content_length(response, 0) &&
        add_security_headers(response, conn, msg) &&
        ov_http_message_close_header(response))
        result = io_send(
            conn->io, conn,
            (ov_memory_pointer){.start = response->buffer->start,
                                .length = response->buffer->length});

    response = ov_http_message_free(response);
    return result;
}

/*----------------------------------------------------------------------------*/

/* Extract host and effective port (defaulting to 443 for HTTPS/WSS) from a
 * Host or Origin authority. Bracketed hosts MUST be valid IPv6 literals.
 * Rejects invalid port digits or authority delimiters. */
static bool extract_authority_host(const uint8_t *start, size_t len,
                                   char *out, size_t out_size,
                                   uint16_t *out_port,
                                   bool *is_ip_literal) {

    if (out_port)
        *out_port = 0;

    if (is_ip_literal)
        *is_ip_literal = false;

    if (!start || (0 == len) || !out || (out_size < 2))
        return false;

    const uint8_t *host_start = start;
    size_t host_len = len;
    const uint8_t *port_start = NULL;
    size_t port_len = 0;
    bool bracketed = false;

    if ('[' == start[0]) {
        bracketed = true;
        const uint8_t *rb = memchr(start + 1, ']', len - 1);
        if (!rb || (rb == start + 1))
            return false;
        host_start = start + 1;
        host_len = (size_t)(rb - host_start);
        size_t consumed = (size_t)((rb + 1) - start);
        if (consumed < len) {
            if (':' != start[consumed])
                return false;
            port_start = start + consumed + 1;
            port_len = len - consumed - 1;
        }
    } else {
        const uint8_t *colon = memchr(start, ':', len);
        if (colon) {
            host_len = (size_t)(colon - start);
            port_start = colon + 1;
            port_len = len - host_len - 1;
        }
    }

    if ((0 == host_len) || (host_len >= out_size))
        return false;

    uint32_t port = 443;
    if (port_start) {
        if ((0 == port_len) || (port_len > 5))
            return false;
        port = 0;
        for (size_t i = 0; i < port_len; i++) {
            if ((port_start[i] < '0') || (port_start[i] > '9'))
                return false;
            port = port * 10 + (uint32_t)(port_start[i] - '0');
        }
        if ((0 == port) || (port > 65535))
            return false;
    }

    for (size_t i = 0; i < host_len; i++) {
        uint8_t c = host_start[i];
        if ((c <= 0x20) || (c >= 0x7f) || ('/' == c) || ('\\' == c) ||
            ('@' == c) || ('?' == c) || ('#' == c))
            return false;
    }

    memcpy(out, host_start, host_len);
    out[host_len] = 0;

    unsigned char addr[sizeof(struct in6_addr)] = {0};
    bool is_ipv6 = (1 == inet_pton(AF_INET6, out, addr));
    if (bracketed && !is_ipv6) {
        out[0] = 0;
        return false;
    }

    if (out_port)
        *out_port = (uint16_t)port;

    if (is_ip_literal)
        *is_ip_literal = is_ipv6 || (1 == inet_pton(AF_INET, out, addr));

    return true;
}

/*----------------------------------------------------------------------------*/

static bool ip_matches_local_socket(int sock, const char *req_host,
                                    uint16_t req_port) {

    if (sock < 0)
        return false;

    struct sockaddr_storage local = {0};
    socklen_t local_len = sizeof(local);

    if (0 != getsockname(sock, (struct sockaddr *)&local, &local_len))
        return false;

    if (AF_INET == local.ss_family) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)&local;
        uint16_t local_port = ntohs(sin->sin_port);
        if ((0 != local_port) && (req_port != local_port))
            return false;

        if (INADDR_ANY != ntohl(sin->sin_addr.s_addr)) {
            struct in_addr req_v4 = {0};
            struct in6_addr req_v6 = {0};
            if (1 == inet_pton(AF_INET, req_host, &req_v4)) {
                if (req_v4.s_addr != sin->sin_addr.s_addr)
                    return false;
            } else if (1 == inet_pton(AF_INET6, req_host, &req_v6)) {
                if (!IN6_IS_ADDR_V4MAPPED(&req_v6) ||
                    (0 != memcmp(&req_v6.s6_addr[12], &sin->sin_addr.s_addr, 4)))
                    return false;
            } else {
                return false;
            }
        }
    } else if (AF_INET6 == local.ss_family) {
        const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)&local;
        uint16_t local_port = ntohs(sin6->sin6_port);
        if ((0 != local_port) && (req_port != local_port))
            return false;

        if (!IN6_IS_ADDR_UNSPECIFIED(&sin6->sin6_addr)) {
            struct in_addr req_v4 = {0};
            struct in6_addr req_v6 = {0};
            if (1 == inet_pton(AF_INET6, req_host, &req_v6)) {
                if (0 != memcmp(&req_v6, &sin6->sin6_addr, sizeof(req_v6)))
                    return false;
            } else if (1 == inet_pton(AF_INET, req_host, &req_v4)) {
                if (!IN6_IS_ADDR_V4MAPPED(&sin6->sin6_addr) ||
                    (0 != memcmp(&sin6->sin6_addr.s6_addr[12], &req_v4.s_addr, 4)))
                    return false;
            } else {
                return false;
            }
        }
    } else {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool host_header_matches_domain(const Connection *conn,
                                       const ov_http_header *host) {

    if (!conn || !host || !host->value.start || (0 == host->value.length))
        return false;

    char host_name[PATH_MAX] = {0};
    uint16_t host_port = 0;
    bool is_ip = false;
    if (!extract_authority_host(host->value.start, host->value.length,
                                host_name, sizeof(host_name), &host_port,
                                &is_ip))
        return false;

    if ((0 != conn->domain[0]) && (0 == strcasecmp(host_name, conn->domain)))
        return true;

    /* If TLS completed without SNI (e.g. IP-literal access to the default
     * domain), allow a valid IP literal Host header only if it matches the
     * local socket's bound address/port so non-SNI clients cannot reflect
     * arbitrary IP literals into CSP connect-src. */
    if (conn->tls.ssl && !conn->tls.sni_present && is_ip &&
        ip_matches_local_socket(conn->socket, host_name, host_port))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool websocket_origin_allowed(const Connection *conn,
                                     const ov_http_message *msg,
                                     const ov_http_header *host_header) {

    if (!conn || !msg || !host_header)
        return false;

    size_t idx = 0;
    const ov_http_header *origin = ov_http_header_get_next(
        msg->header, msg->config.header.capacity, &idx, "Origin");

    if (!origin)
        return conn->https.allow_missing_origin;

    /* Reject duplicate Origin headers */
    if (ov_http_header_get_next(msg->header, msg->config.header.capacity, &idx,
                                "Origin"))
        return false;

    /* A page of another server of the domain (csp.origins), e.g. the one
     * whose backup this server is. Listed as the browser sends it. */
    ov_domain *domain =
        (0 != conn->domain[0]) ? ov_io_get_domain(conn->io, conn->domain)
                               : NULL;

    for (size_t i = 0; domain && (i < OV_DOMAIN_CSP_ORIGINS_MAX); i++) {

        const char *listed = domain->config.csp.origin[i];
        if (0 == listed[0]) break;

        if ((0 == strncasecmp(listed, "https://", 8)) && origin->value.start &&
            (strlen(listed) == origin->value.length) &&
            (0 == strncasecmp(listed, (const char *)origin->value.start,
                              origin->value.length)))
            return true;
    }

    /* WSS endpoints require https:// origins (blocks null and http:// downgrades). */
    const size_t scheme_len = 8;
    if (!origin->value.start || (origin->value.length <= scheme_len) ||
        (0 != strncasecmp((const char *)origin->value.start, "https://",
                          scheme_len)))
        return false;

    char origin_host[PATH_MAX] = {0};
    uint16_t origin_port = 0;
    bool origin_is_ip = false;
    if (!extract_authority_host(origin->value.start + scheme_len,
                                origin->value.length - scheme_len, origin_host,
                                sizeof(origin_host), &origin_port,
                                &origin_is_ip))
        return false;

    char req_host[PATH_MAX] = {0};
    uint16_t req_port = 0;
    bool req_is_ip = false;
    if (!extract_authority_host(host_header->value.start,
                                host_header->value.length, req_host,
                                sizeof(req_host), &req_port, &req_is_ip))
        return false;

    /* RFC 6454 Same-Origin Policy: Origin port MUST match request Host port. */
    if (origin_port != req_port)
        return false;

    if ((0 != conn->domain[0]) && (0 == strcasecmp(origin_host, conn->domain)))
        return true;

    if (conn->tls.ssl && !conn->tls.sni_present && origin_is_ip && req_is_ip &&
        (0 == strcasecmp(origin_host, req_host))) {
        return ip_matches_local_socket(conn->socket, req_host, req_port);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool answer_payload_too_large(Connection *conn,
                                     const ov_http_message *msg) {

    return answer_status_empty(conn, msg, 413, OV_HTTP_PAYLOAD_TO_LARGE);
}

/*----------------------------------------------------------------------------*/

static bool answer_not_found(Connection *conn, const ov_http_message *msg) {

    /* The file of the request is not there (or is none which is served:
     * outside of the document root, a link, a directory). All of them
     * are answered alike, the connection stays open for the next
     * request. */

    return answer_status_empty(conn, msg, 404, OV_HTTP_NOT_FOUND);
}

/*----------------------------------------------------------------------------*/

static bool answer_range(Connection *conn, int fd, const char *path,
                         const ov_http_message *msg, size_t all, size_t from,
                         size_t last) {

    ov_http_message *response = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;

    OV_ASSERT(conn);
    OV_ASSERT(msg);
    OV_ASSERT(path);

    if ((fd < 0) || (last < from) || (last >= all))
        goto error;

    size = (last - from) + 1;
    if (size > OV_IO_HTTP_MAX_FILE_SIZE)
        return answer_payload_too_large(conn, msg);

    bool stream_body =
        !conn->io_data.file_stream.active && (size > OV_IO_HTTP_STREAM_CHUNK);

    if (!stream_body && !read_fd_slice(fd, from, size, &buffer)) {
        ov_log_error("failed to partial read file %s", path);
        goto error;
    }

    response = ov_http_create_status_string(msg->config, msg->version, 206,
                                            OV_HTTP_PARTIAL_CONTENT);

    if (!ov_http_message_add_header_string(response, "server",
                                           conn->io->config.name))
        goto error;

    if (!ov_http_message_set_date(response))
        goto error;

    if (!ov_http_message_set_content_length(response, size))
        goto error;

    if (!ov_http_message_set_content_range(response, all, from, last))
        goto error;

    {
        const char *ext = extract_file_extension(path);
        const char *mimetype =
            ext ? ov_mimetype_from_file_extension(ext, strlen(ext)) : NULL;
        if (!ov_http_message_add_content_type(
                response, mimetype ? mimetype : "application/octet-stream",
                NULL))
            goto error;
    }

    if (!add_security_headers(response, conn, msg))
        goto error;

    if (!ov_http_message_close_header(response))
        goto error;

    if (stream_body) {
        int dup_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        if (dup_fd < 0)
            goto error;
        conn->io_data.file_stream.fd = dup_fd;
        conn->io_data.file_stream.offset = (off_t)from;
        conn->io_data.file_stream.remaining = size;
        conn->io_data.file_stream.active = true;
    } else if ((size > 0) &&
               !ov_http_message_add_body(
                   response,
                   (ov_memory_pointer){.start = buffer, .length = size})) {
        goto error;
    }

    if (!ov_io_send(conn->io, conn->socket, (ov_memory_pointer){
        .start = response->buffer->start,
        .length = response->buffer->length
    })) {
        if (stream_body)
            connection_file_stream_close(conn);
        goto error;
    }

    // from here on nothing is sent before the file, see io_send
    if (stream_body && conn->io_data.file_stream.active)
        conn->io_data.file_stream.header_queued = true;

    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return true;
error:
    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool process_get(Connection *conn,
                        const ov_http_message *msg) {

    char path[PATH_MAX] = {0};

    ov_http_message *response = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;
    int fd = -1;

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    struct stat st = {0};
    if (!open_docroot_file(conn, msg, &fd, &st, path, sizeof(path)))
        return answer_not_found(conn, msg);

    const ov_http_header *range =
        ov_http_header_get(msg->header, msg->config.header.capacity, "Range");

    if (range) {

        size_t from = 0;
        size_t last = 0;

        switch (parse_range(range, (size_t)st.st_size, &from, &last)) {

        case RANGE_VALID: {
            bool ok = answer_range(conn, fd, path, msg, (size_t)st.st_size,
                                   from, last);
            close(fd);
            return ok;
        }

        case RANGE_UNSATISFIABLE:
            close(fd);
            return answer_range_unsatisfiable(conn, msg, (size_t)st.st_size);

        case RANGE_IGNORE:
            break;
        }
    }

    size = (size_t)st.st_size;
    if (size > OV_IO_HTTP_MAX_FILE_SIZE) {
        ov_log_warning("Refusing oversized static file %s (%zu bytes > %u)",
                       path, size, OV_IO_HTTP_MAX_FILE_SIZE);
        close(fd);
        return answer_payload_too_large(conn, msg);
    }

    bool stream_body =
        !conn->io_data.file_stream.active && (size > OV_IO_HTTP_STREAM_CHUNK);

    if (!stream_body) {
        if (!read_fd_slice(fd, 0, size, &buffer)) {
            ov_log_error("failed to read file %s", path);
            goto error;
        }
        close(fd);
        fd = -1;
    }

    const char *ext = extract_file_extension(path);
    const char *mimetype =
        ext ? ov_mimetype_from_file_extension(ext, strlen(ext)) : NULL;

    response = ov_http_create_status_string(
        conn->io->config.http_message, (ov_http_version){.major = 1, .minor = 1},
        200, OV_HTTP_OK);

    if (!ov_http_message_add_header_string(response, "server",
                                           conn->io->config.name))
        goto error;

    if (!ov_http_message_set_date(response))
        goto error;

    if (!ov_http_message_set_content_length(response, size))
        goto error;

    /* unknown: as a part of it (see the range), nothing the browser runs */
    if (!ov_http_message_add_content_type(
            response, mimetype ? mimetype : "application/octet-stream", NULL))
        goto error;

    if (!ov_http_message_add_header_string(response, "Accept-Ranges", "bytes"))
        goto error;

    if (!add_security_headers(response, conn, msg))
        goto error;

    if (!ov_http_message_close_header(response))
        goto error;

    if (stream_body) {
        conn->io_data.file_stream.fd = fd;
        conn->io_data.file_stream.offset = 0;
        conn->io_data.file_stream.remaining = size;
        conn->io_data.file_stream.active = true;
        fd = -1; /* ownership transferred to conn->io_data.file_stream */
    } else if ((size > 0) &&
               !ov_http_message_add_body(
                   response,
                   (ov_memory_pointer){.start = buffer, .length = size})) {
        goto error;
    }

    if (!ov_io_send(conn->io, conn->socket, (ov_memory_pointer){
        .start = response->buffer->start,
        .length = response->buffer->length
    })) {
        if (stream_body)
            connection_file_stream_close(conn);
        goto error;
    }

    // from here on nothing is sent before the file, see io_send
    if (stream_body && conn->io_data.file_stream.active)
        conn->io_data.file_stream.header_queued = true;

    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return true;
error:
    if (fd >= 0)
        close(fd);
    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool process_head(Connection *conn,
                         const ov_http_message *msg) {

    char path[PATH_MAX] = {0};

    ov_http_message *response = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;
    int fd = -1;

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    // Range is defined for GET only (RFC 9110 14.2)

    struct stat st = {0};
    if (!open_docroot_file(conn, msg, &fd, &st, path, sizeof(path)))
        return answer_not_found(conn, msg);
    close(fd);
    fd = -1;
    size = (size_t)st.st_size;
    if (size > OV_IO_HTTP_MAX_FILE_SIZE) {
        ov_log_warning("Refusing oversized static file %s (%zu bytes > %u)",
                       path, size, OV_IO_HTTP_MAX_FILE_SIZE);
        return answer_payload_too_large(conn, msg);
    }

    const char *ext = extract_file_extension(path);
    const char *mimetype =
        ext ? ov_mimetype_from_file_extension(ext, strlen(ext)) : NULL;

    response = ov_http_create_status_string(
        conn->io->config.http_message, (ov_http_version){.major = 1, .minor = 1},
        200, OV_HTTP_OK);

    if (!ov_http_message_add_header_string(response, "server",
                                           conn->io->config.name))
        goto error;

    if (!ov_http_message_set_date(response))
        goto error;

    if (!ov_http_message_set_content_length(response, size))
        goto error;

    /* unknown: as a part of it (see the range), nothing the browser runs */
    if (!ov_http_message_add_content_type(
            response, mimetype ? mimetype : "application/octet-stream", NULL))
        goto error;

    if (!ov_http_message_add_header_string(response, "Accept-Ranges", "bytes"))
        goto error;

    if (!add_security_headers(response, conn, msg))
        goto error;

    if (!ov_http_message_close_header(response))
        goto error;

    if (!ov_io_send(conn->io, conn->socket, (ov_memory_pointer){
        .start = response->buffer->start,
        .length = response->buffer->length
    })) goto error;

    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return true;
error:
    if (fd >= 0)
        close(fd);
    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return false;
}


/*----------------------------------------------------------------------------*/

/* An answer to a request which is refused, then the connection is closed
 * once the answer is sent (the requests behind it are not answered).
 * Closed without an answer, the client could not tell a refused request
 * from a broken connection.
 *
 * @param allow the methods which are allowed (a 405), or NULL */
static bool answer_refused_as(Connection *conn, const ov_http_message *msg,
                              uint16_t code, const char *phrase,
                              const char *allow, bool of_policy);

static bool answer_refused(Connection *conn, const ov_http_message *msg,
                           uint16_t code, const char *phrase,
                           const char *allow) {

    return answer_refused_as(conn, msg, code, phrase, allow, false);
}

/* A refusal of what is configured: a Host which is not the one of the
 * domain, an Origin not allowed. Not told as an error of the peer. */
static bool answer_refused_policy(Connection *conn, const ov_http_message *msg,
                                  uint16_t code, const char *phrase) {

    return answer_refused_as(conn, msg, code, phrase, NULL, true);
}

static bool answer_refused_as(Connection *conn, const ov_http_message *msg,
                              uint16_t code, const char *phrase,
                              const char *allow, bool of_policy) {

    OV_ASSERT(conn);
    OV_ASSERT(msg);
    OV_ASSERT(phrase);

    bool result = false;

    /* A request refused: of a peer which does not speak HTTP as it should
     * (400, 501, too large). A refusal of policy (Host, Origin, 405 of a
     * method) is not: a domain configured wrongly makes each browser get it,
     * which is no flood of anybody. */
    if (of_policy)
        ; // not of the peer
    else if ((413 == code) || (414 == code) || (431 == code))
        peer_reason(conn, OV_IO_PEER_REASON_TOO_LARGE);
    else if ((400 == code) || (501 == code))
        peer_reason(conn, OV_IO_PEER_REASON_PROTOCOL);

    ov_http_message *response = ov_http_create_status_string(
        msg->config, msg->version, code, phrase);

    if (response &&
        ov_http_message_add_header_string(response, "server",
                                          conn->io->config.name) &&
        ov_http_message_set_date(response) &&
        ov_http_message_set_content_length(response, 0) &&
        (!allow ||
         ov_http_message_add_header_string(response, "Allow", allow)) &&
        ov_http_message_add_header_string(response, "Connection", "close") &&
        add_security_headers(response, conn, msg) &&
        ov_http_message_close_header(response))
        result = io_send(
            conn->io, conn,
            (ov_memory_pointer){.start = response->buffer->start,
                                .length = response->buffer->length});

    response = ov_http_message_free(response);

    if (result) {

        // the rest of the request may be on its way
        conn->linger = true;
        close_after_flush(conn->io, conn);
    }

    return result;
}

/*----------------------------------------------------------------------------*/

static bool answer_too_large(ov_io *self, Connection *conn, uint16_t code) {

    ov_http_message request = {.config = self->config.http_message,
                               .version = {.major = 1, .minor = 1}};

    const char *phrase = "Content Too Large";
    if (414 == code) phrase = "URI Too Long";
    if (431 == code) phrase = "Request Header Fields Too Large";

    return answer_refused(conn, &request, code, phrase, NULL);
}

/*----------------------------------------------------------------------------*/

/* An input which is no HTTP request: logged, and closed without answer. One with
 * a URI or body which is too large (limit, of the parser) is answered, as is one
 * with a line of the header which is too long (e.g. of many cookies) is answered: it
 * was a connection closed for no reason anyone could find. */
static bool refuse_input(ov_io *self, Connection *conn, ov_http_limit limit) {

    if (OV_HTTP_LIMIT_NONE != limit) {

        const bool uri = (OV_HTTP_LIMIT_URI == limit);
        ov_log_warning("%i - HTTP request refused: %s too large", conn->socket,
                       uri ? "URI" : "body");
        return answer_too_large(self, conn, uri ? 414 : 413);
    }

    const ov_buffer *in = conn->io_data.in.buffer;
    size_t max = self->config.http_message.header.max_bytes_line;
    if (0 == max)
        max = ov_http_message_config_init((ov_http_message_config){0})
                  .header.max_bytes_line;

    size_t max_head = ov_http_message_config_init(self->config.http_message)
                          .header.max_bytes;

    // the head only: a line of a body may be of any length
    bool too_long = false;
    size_t length = 0;

    // the first line is the request
    const size_t max_lines =
        1 + ov_http_message_config_init(self->config.http_message)
                .header.capacity;
    size_t lines = 0;

    for (size_t i = conn->io_data.in.offset; in && (i < in->length); i++) {

        if ('\n' != in->start[i]) {
            length++;

            // (the end of a line is no part of it)
            const size_t line = ('\r' == in->start[i]) ? length - 1 : length;

            too_long = too_long || (line > max) ||
                       // (one more line than there may be, but for the end)
                       ((lines >= max_lines) && ('\r' != in->start[i])) ||
                       (i - conn->io_data.in.offset >= max_head);
            continue;
        }

        if ((0 == length) || ((1 == length) && ('\r' == in->start[i - 1])))
            break;

        length = 0;
        lines++;
    }

    if (!too_long) {
        ov_log_info("%i - input is no HTTP request, closing", conn->socket);
        return false;
    }

    ov_log_warning("%i - HTTP request refused: a header line of more than %zu "
                   "bytes, more than %zu together, or too many of them",
                   conn->socket, max, max_head);

    return answer_too_large(self, conn, 431);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool refuse_too_large(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    const ov_buffer *in = conn->io_data.in.buffer;

    // an answer cannot be sent behind the ones which wait
    if (conn->closing || out_pending(conn) || !in ||
        (in->length <= conn->io_data.in.offset))
        return false;

    const char *start = (const char *)in->start + conn->io_data.in.offset;
    const size_t length = in->length - conn->io_data.in.offset;
    const char *end = ov_string_find(start, length, "\r\n\r\n", 4);

    // the body is the cause only, if there is one behind a head of valid size
    const size_t max_head =
        ov_http_message_config_init(self->config.http_message).header.max_bytes;
    const size_t head = end ? (size_t)(end - start) + 4 : length;

    return answer_too_large(
        self, conn, ((head >= length) || (head > max_head)) ? 431 : 413);
}

/*----------------------------------------------------------------------------*/

/* A method of RFC 9110 (or PATCH, RFC 5789) which the file server does not
 * serve: 405, any other one is not implemented at all: 501 */
static bool is_known_method(const ov_http_message *msg) {

    static const char *const known[] = {
        OV_HTTP_METHOD_POST,    OV_HTTP_METHOD_PUT,     OV_HTTP_METHOD_DELETE,
        OV_HTTP_METHOD_CONNECT, OV_HTTP_METHOD_OPTIONS, OV_HTTP_METHOD_TRACE,
        "PATCH"};

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {

        if (ov_http_is_request(msg, known[i]))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool process_https_message(Connection *conn, const ov_http_message *msg) {

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    if ((0 != msg->status.code) || !msg->request.method.start ||
        (0 == msg->request.method.length) || !msg->request.uri.start ||
        (0 == msg->request.uri.length)) {
        ov_http_message err_req = {.config = msg->config,
                                   .version = {.major = 1, .minor = 1}};
        return answer_refused(conn, &err_req, 400, "Bad Request", NULL);
    }

    const ov_http_header *header_host = ov_http_header_get_unique(
        msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);

    // without a Host the request is invalid, another one is of the config
    if (!header_host) {
        ov_log_warning("HTTP Host header missing for domain %s at socket %i",
                       conn->domain, conn->socket);
        return answer_refused(conn, msg, 400, "Bad Request", NULL);
    }

    if (!host_header_matches_domain(conn, header_host)) {
        ov_log_warning("HTTP Host header mismatch for domain %s at socket %i",
                       conn->domain, conn->socket);
        return answer_refused_policy(conn, msg, 400, "Bad Request");
    }

    ov_domain *domain = ov_io_get_domain(conn->io, conn->domain);
    if (!domain) goto error;

    if (conn->https.callbacks.callback){

        if (!conn->https.callbacks.callback(
            conn->https.callbacks.userdata,
            conn->socket,
            conn->domain,
            domain->config.path,
            msg)) goto error;

        return true;
    
    } else {

        if (ov_http_is_request(msg, OV_HTTP_METHOD_GET))
            return process_get(conn, msg);

        if (ov_http_is_request(msg, OV_HTTP_METHOD_HEAD))
            return process_head(conn, msg);

        ov_log_debug("HTTP METHOD NOT IMPLEMENTED.");

        if (is_known_method(msg))
            return answer_refused(conn, msg, 405, "Method Not Allowed",
                                  "GET, HEAD");

        return answer_refused(conn, msg, 501, "Not Implemented", NULL);
    }

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* RFC 9112 §9.3 / §9.6: determine whether the HTTP connection should close
 * after the response (Connection: close, or HTTP/1.0 without keep-alive). */
static bool http_should_close(const ov_http_message *msg) {

    if (!msg)
        return true;

    bool has_close = false;
    bool has_keep_alive = false;

    size_t idx = 0;
    const ov_http_header *hdr = NULL;

    while (NULL != (hdr = ov_http_header_get_next(
                        msg->header, msg->config.header.capacity, &idx,
                        OV_HTTP_KEY_CONNECTION))) {
        const uint8_t *p = hdr->value.start;
        const uint8_t *end = p ? (p + hdr->value.length) : NULL;

        while (p && (p < end)) {
            while ((p < end) && ((' ' == *p) || ('\t' == *p) || (',' == *p)))
                p++;
            const uint8_t *tok = p;
            while ((p < end) && (',' != *p) && (' ' != *p) && ('\t' != *p))
                p++;
            size_t len = (size_t)(p - tok);
            if ((5 == len) && (0 == strncasecmp((const char *)tok, "close", 5)))
                has_close = true;
            else if ((10 == len) &&
                     (0 == strncasecmp((const char *)tok, "keep-alive", 10)))
                has_keep_alive = true;
        }
    }

    if (has_close)
        return true;

    if (0 == msg->version.minor)
        return !has_keep_alive;

    return false;
}

/*----------------------------------------------------------------------------*/

/* Process one HTTP request. conn MAY be closed (and freed) when this
 * function returns: a callback of the user is called. */
static bool process_https(ov_io *self, Connection *conn, ov_http_message *msg) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(msg);

    ov_http_message *out = NULL;
    bool is_handshake = false;
    bool result = false;
    const int sock = conn->socket;
    const uint64_t cid = conn->id;
    const bool should_close = http_should_close(msg);

    /* This server speaks HTTP/1.0 and HTTP/1.1 only. */
    if ((1 != msg->version.major) || (msg->version.minor > 1)) {
        msg = ov_http_message_free(msg);
        return false;
    }

    /* Reject incoming HTTP response status lines or malformed request lines */
    if ((0 != msg->status.code) || !msg->request.method.start ||
        (0 == msg->request.method.length) || !msg->request.uri.start ||
        (0 == msg->request.uri.length)) {
        ov_log_warning("%i - HTTP response/malformed start line rejected",
                       conn->socket);
        ov_http_message err_req = {.config = msg->config,
                                   .version = {.major = 1, .minor = 1}};
        result = answer_refused(conn, &err_req, 400, "Bad Request", NULL);
        msg = ov_http_message_free(msg);
        return result;
    }

    /* Defense-in-depth: reject Transfer-Encoding on HTTP/1.0 (RFC 9112 §6.1) */
    if ((1 == msg->version.major) && (0 == msg->version.minor) &&
        ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_HTTP_KEY_TRANSFER_ENCODING)) {
        ov_log_warning("%i - HTTP/1.0 Transfer-Encoding rejected", conn->socket);
        result = answer_refused(conn, msg, 400, "Bad Request", NULL);
        msg = ov_http_message_free(msg);
        return result;
    }

    if (ov_websocket_process_handshake_request(msg, &out, &is_handshake)) {

        if (out && out->buffer) {

            const ov_http_header *header_host = ov_http_header_get_unique(
                msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);

            char uri_buf[PATH_MAX] = {0};
            int uri_len =
                snprintf(uri_buf, PATH_MAX, "%.*s",
                         (int)msg->request.uri.length, msg->request.uri.start);

            ov_domain *domain = ov_io_get_domain(self, conn->domain);

            if ((uri_len < 0) || (uri_len >= PATH_MAX) ||
                ov_http_header_get(msg->header, msg->config.header.capacity,
                                   OV_HTTP_KEY_CONTENT_LENGTH) ||
                ov_http_header_get(msg->header, msg->config.header.capacity,
                                   OV_HTTP_KEY_TRANSFER_ENCODING)) {

                ov_log_warning("Refused WS upgrade: invalid URI at socket %i",
                               conn->socket);
                result = answer_refused(conn, msg, 400, "Bad Request", NULL);

            } else if (!host_header_matches_domain(conn, header_host)) {

                ov_log_warning("Refused WS upgrade: invalid Host at socket %i",
                               conn->socket);
                result = answer_refused_policy(conn, msg, 400, "Bad Request");

            } else if (!websocket_origin_allowed(conn, msg, header_host)) {

                ov_log_warning("Refused WS upgrade: disallowed Origin at socket %i",
                               conn->socket);
                result = answer_refused_policy(conn, msg, 403, "Forbidden");

            } else if (!domain || !domain->event_handler.uri ||
                       !ov_dict_get(domain->event_handler.uri, uri_buf)) {

                ov_log_warning("Refused WS upgrade: unregistered URI %s at socket %i",
                               uri_buf, conn->socket);
                result = answer_status_empty(conn, msg, 404, "Not Found");
                if (result && should_close)
                    close_after_flush(self, conn);

            } else {

                memcpy(conn->uri, uri_buf, (size_t)uri_len + 1);

                /* The response is sent as it is (io_send, the connection is
                 * no websocket yet) and does not close the connection */

                result = io_send(
                    self, conn,
                    (ov_memory_pointer){.start = out->buffer->start,
                                        .length = out->buffer->length});

                if (result)
                    conn->type = OV_IO_WEBSOCKET_CONNECTION;
            }
        }

    } else if (out && out->buffer) {

        /* Failed WebSocket handshake with an explicit HTTP error response
         * (e.g. 426 Upgrade Required with Connection: close): send it and
         * close behind it so pipelined requests cannot reuse the socket. */
        result = io_send(self, conn,
                         (ov_memory_pointer){.start = out->buffer->start,
                                             .length = out->buffer->length});
        close_after_flush(self, conn);

    } else if (is_handshake) {

        /* Malformed WebSocket upgrade (e.g. invalid key or HTTP/1.0): never
         * fall back to the HTTP GET handler; respond 400 with Connection: close. */
        result = answer_refused(conn, msg, 400, "Bad Request", NULL);

    } else {

        // conn is not to be used behind this call
        result = process_https_message(conn, msg);

        if (result && should_close) {
            Connection *live = connection_get(self, sock, cid);
            if (live && (OV_IO_WEBSOCKET_CONNECTION != live->type))
                close_after_flush(self, live);
        }
    }

    out = ov_http_message_free(out);
    msg = ov_http_message_free(msg);
    return result;
}

/*----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------*/

/* @returns false if the connection is to be closed (if it still exists) */
OV_IO_INTERNAL bool process_https_input(ov_io *self, int socket, uint64_t id) {

    OV_ASSERT(self);

    while (true) {

        /* Looked up for each message: the connection MAY have been closed
         * by what was called for the last one. */

        Connection *conn = connection_get(self, socket, id);
        if (!conn)
            return true;

        if (conn->closing) {
            connection_input_compact(conn);
            return true;
        }

        // upgraded by the last message, the rest of the input are frames
        if (OV_IO_WEBSOCKET_CONNECTION == conn->type)
            return process_websocket_input(self, socket, id);

        if (!conn->io_data.in.buffer)
            return true;

        /* One answer at a time: a request is processed once the answers
         * before it are sent. A peer MAY send many requests at once and
         * read slowly, or never. */

        if (out_pending(conn)) {
            connection_input_compact(conn);
            return input_pause(self, conn);
        }

        /* Messages are taken from the input at an offset: a copy of the
         * rest of the input for each message made many pipelined messages
         * quadratic. */

        ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

        ov_http_message *msg = ov_http_message_pop_at(
            conn->io_data.in.buffer, &conn->io_data.in.offset,
            &self->config.http_message, &conn->io_data.in.http, &state);

        const ov_http_limit limit = conn->io_data.in.http.limit;

        if ((OV_HTTP_PARSER_SUCCESS != state) ||
            (conn->io_data.in.offset >= conn->io_data.in.buffer->length))
            connection_input_compact(conn);

        switch (state) {

        case OV_HTTP_PARSER_SUCCESS:

            if (!msg)
                return true;

            // see check_connection_timeout
            conn->established = true;
            conn->messages++;

            if (!process_https(self, conn, msg))
                return false;

            break;

        case OV_HTTP_PARSER_PROGRESS:

            msg = ov_http_message_free(msg);
            return true;

        default:
            msg = ov_http_message_free(msg);
            return refuse_input(self, conn, limit);
        }
    }

    return true;
}
