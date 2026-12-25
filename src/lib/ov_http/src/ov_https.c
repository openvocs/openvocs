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
        @file           ov_https.c
        @author         Markus Töpfer

        @date           2026-11-12

        Synchronous HTTPS GET client implemented directly over POSIX sockets
        and OpenSSL (no libcurl dependency).

        ------------------------------------------------------------------------
*/
#include "../include/ov_https.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_dir.h>
#include <ov_encryption/ov_pqc.h>
#include <ov_log/ov_log.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

/*----------------------------------------------------------------------------*/

#define OV_HTTPS_MAX_FILE_BYTES (512ULL * 1024ULL * 1024ULL)
#define OV_HTTPS_MAX_HEADER_BYTES (64U * 1024U)

/* Interim responses (1xx) before the one to the request */
#define OV_HTTPS_MAX_INTERIM 8
#define OV_HTTPS_IO_BUF_SIZE (16U * 1024U)
#define OV_HTTPS_CONNECT_TIMEOUT_MS 15000
#define OV_HTTPS_TOTAL_TIMEOUT_MS 120000

/*----------------------------------------------------------------------------*/

typedef struct {
    FILE *fp;
    size_t written;
    size_t max_bytes;
    bool overflow;
} ov_https_write_ctx;

typedef struct {
    char host[256];
    char port[8];
    char host_header[280];
    char target[4096];
    char filename[256];
    bool is_ip;
} ov_https_url;

/*----------------------------------------------------------------------------*/

static int64_t monotonic_ms(void) {

    struct timespec ts;
    if (0 != clock_gettime(CLOCK_MONOTONIC, &ts))
        return 0;

    return ((int64_t)ts.tv_sec * 1000LL) + ((int64_t)ts.tv_nsec / 1000000LL);
}

/*----------------------------------------------------------------------------*/

static int remaining_ms(int64_t deadline_ms) {

    int64_t now = monotonic_ms();
    if (now >= deadline_ms)
        return 0;

    int64_t diff = deadline_ms - now;
    if (diff > (int64_t)INT_MAX)
        return INT_MAX;

    return (int)diff;
}

/*----------------------------------------------------------------------------*/

static bool is_safe_filename(const char *name) {

    if (!name || !name[0])
        return false;

    size_t len = strnlen(name, 256);
    if (0 == len || len > 255)
        return false;

    if ('.' == name[0] || '-' == name[0])
        return false;

    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '+' ||
                  c == '~' || c == '-';
        if (!ok)
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_valid_hostname(const char *host) {

    if (!host || !host[0])
        return false;

    size_t len = strnlen(host, 254);
    if (0 == len || len > 253)
        return false;

    if ('-' == host[0] || '.' == host[0])
        return false;

    for (size_t i = 0; i < len; i++) {
        char c = host[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok)
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool parse_https_url(const char *url_string, ov_https_url *out) {

    if (!url_string || !out)
        return false;

    memset(out, 0, sizeof(*out));

    /* Reject empty string or any ASCII control characters / whitespace */
    for (const char *p = url_string; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20 || c == 0x7f)
            return false;
    }

    if (0 != strncasecmp(url_string, "https://", 8))
        return false;

    const char *authority = url_string + 8;
    const char *frag = strchr(authority, '#');
    size_t url_tail_len = frag ? (size_t)(frag - authority) : strlen(authority);
    const char *end = authority + url_tail_len;

    const char *slash = memchr(authority, '/', (size_t)(end - authority));
    if (!slash)
        return false;

    size_t auth_len = (size_t)(slash - authority);
    if (0 == auth_len)
        return false;

    /* Reject userinfo (@) in authority */
    if (NULL != memchr(authority, '@', auth_len))
        return false;

    const char *host_start = authority;
    size_t host_len = 0;
    const char *port_start = NULL;
    size_t port_len = 0;
    bool bracketed_v6 = false;

    if ('[' == authority[0]) {
        const char *rb = memchr(authority + 1, ']', auth_len - 1);
        if (!rb)
            return false;

        bracketed_v6 = true;
        host_start = authority + 1;
        host_len = (size_t)(rb - host_start);

        const char *after = rb + 1;
        if (after < slash) {
            if (':' != *after)
                return false;
            port_start = after + 1;
            port_len = (size_t)(slash - port_start);
            if (0 == port_len)
                return false;
        }
    } else {
        const char *colon = memchr(authority, ':', auth_len);
        if (colon) {
            /* Multiple colons without brackets is invalid */
            if (NULL != memchr(colon + 1, ':', (size_t)(slash - (colon + 1))))
                return false;
            host_len = (size_t)(colon - authority);
            port_start = colon + 1;
            port_len = (size_t)(slash - port_start);
            if (0 == port_len)
                return false;
        } else {
            host_len = auth_len;
        }
    }

    if (0 == host_len || host_len >= sizeof(out->host))
        return false;

    memcpy(out->host, host_start, host_len);
    out->host[host_len] = '\0';

    struct in_addr v4;
    struct in6_addr v6;
    if (bracketed_v6) {
        if (1 != inet_pton(AF_INET6, out->host, &v6))
            return false;
        out->is_ip = true;
    } else if (1 == inet_pton(AF_INET, out->host, &v4)) {
        out->is_ip = true;
    } else if (is_valid_hostname(out->host)) {
        out->is_ip = false;
    } else {
        return false;
    }

    unsigned long port_num = 443;
    if (port_start) {
        if (port_len > 5)
            return false;
        port_num = 0;
        for (size_t i = 0; i < port_len; i++) {
            if (!isdigit((unsigned char)port_start[i]))
                return false;
            port_num = port_num * 10 + (unsigned long)(port_start[i] - '0');
        }
        if (0 == port_num || port_num > 65535)
            return false;
    }

    int n = snprintf(out->port, sizeof(out->port), "%lu", port_num);
    if (n <= 0 || (size_t)n >= sizeof(out->port))
        return false;

    if (bracketed_v6) {
        if (443 == port_num) {
            n = snprintf(out->host_header, sizeof(out->host_header), "[%s]",
                         out->host);
        } else {
            n = snprintf(out->host_header, sizeof(out->host_header), "[%s]:%lu",
                         out->host, port_num);
        }
    } else {
        if (443 == port_num) {
            n = snprintf(out->host_header, sizeof(out->host_header), "%s",
                         out->host);
        } else {
            n = snprintf(out->host_header, sizeof(out->host_header), "%s:%lu",
                         out->host, port_num);
        }
    }
    if (n <= 0 || (size_t)n >= sizeof(out->host_header))
        return false;

    size_t target_len = (size_t)(end - slash);
    if (0 == target_len || target_len >= sizeof(out->target))
        return false;

    memcpy(out->target, slash, target_len);
    out->target[target_len] = '\0';

    /* Extract filename from path portion (before '?') */
    const char *qmark = memchr(out->target, '?', target_len);
    size_t path_len = qmark ? (size_t)(qmark - out->target) : target_len;
    if (0 == path_len || '/' == out->target[path_len - 1])
        return false;

    const char *last_slash = NULL;
    for (size_t i = path_len; i > 0; i--) {
        if ('/' == out->target[i - 1]) {
            last_slash = out->target + (i - 1);
            break;
        }
    }
    if (!last_slash)
        return false;

    const char *fname = last_slash + 1;
    size_t fname_len = (size_t)((out->target + path_len) - fname);
    if (0 == fname_len || fname_len >= sizeof(out->filename))
        return false;

    memcpy(out->filename, fname, fname_len);
    out->filename[fname_len] = '\0';

    if (!is_safe_filename(out->filename)) {
        ov_log_error("Rejecting unsafe download filename.");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static size_t write_data(void *ptr, size_t size, size_t nmemb, void *userdata) {

    ov_https_write_ctx *ctx = (ov_https_write_ctx *)userdata;
    if (!ctx || !ctx->fp)
        return 0;
    if (0 == size || 0 == nmemb)
        return 0;
    if (nmemb > (SIZE_MAX / size)) {
        ctx->overflow = true;
        return 0;
    }
    size_t bytes = size * nmemb;
    if (ctx->max_bytes > 0 &&
        (bytes > ctx->max_bytes || ctx->written > ctx->max_bytes - bytes)) {
        ctx->overflow = true;
        return 0;
    }
    size_t n = fwrite(ptr, size, nmemb, ctx->fp);
    ctx->written += n * size;
    return n;
}

/*----------------------------------------------------------------------------*/

static bool write_body_chunk(ov_https_write_ctx *ctx, const uint8_t *data,
                             size_t len) {

    if (0 == len)
        return true;

    return len == write_data((void *)data, 1, len, ctx);
}

/*----------------------------------------------------------------------------*/

static int connect_with_timeout(const char *host, const char *port,
                                int64_t connect_deadline_ms) {

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    int gai = getaddrinfo(host, port, &hints, &res);
    if (0 != gai || !res) {
        ov_log_error("Failed to resolve %s:%s (%s)", host, port,
                     gai_strerror(gai));
        return -1;
    }

    int connected_fd = -1;

    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {

        int rem = remaining_ms(connect_deadline_ms);
        if (rem <= 0)
            break;

        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
            continue;

        int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || -1 == fcntl(fd, F_SETFD, FD_CLOEXEC) ||
            -1 == fcntl(fd, F_SETFL, flags | O_NONBLOCK)) {
            close(fd);
            continue;
        }

#ifdef SO_NOSIGPIPE
        int one = 1;
        (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (0 == rc) {
            connected_fd = fd;
            break;
        }

        // (interrupted, the connect goes on: POSIX)
        if ((EINPROGRESS != errno) && (EINTR != errno)) {
            close(fd);
            continue;
        }

        bool ok = false;
        while (true) {
            rem = remaining_ms(connect_deadline_ms);
            if (rem <= 0)
                break;

            struct pollfd pfd = {.fd = fd, .events = POLLOUT};
            int pr = poll(&pfd, 1, rem);
            if (pr < 0) {
                if (EINTR == errno)
                    continue;
                break;
            }
            if (0 == pr)
                break;

            int so_err = 0;
            socklen_t so_len = sizeof(so_err);
            if (0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) &&
                0 == so_err) {
                ok = true;
            }
            break;
        }

        if (ok) {
            connected_fd = fd;
            break;
        }

        close(fd);
    }

    freeaddrinfo(res);
    return connected_fd;
}

/*----------------------------------------------------------------------------*/

static bool wait_for_ssl(SSL *ssl, int fd, int ssl_ret, int64_t deadline_ms) {

    int err = SSL_get_error(ssl, ssl_ret);
    short events = 0;

    if (SSL_ERROR_WANT_READ == err) {
        events = POLLIN;
    } else if (SSL_ERROR_WANT_WRITE == err) {
        events = POLLOUT;
    } else {
        return false;
    }

    while (true) {
        int rem = remaining_ms(deadline_ms);
        if (rem <= 0)
            return false;

        struct pollfd pfd = {.fd = fd, .events = events};
        int pr = poll(&pfd, 1, rem);
        if (pr > 0)
            return true;
        if (pr < 0 && EINTR == errno)
            continue;
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool ssl_connect_bounded(SSL *ssl, int fd, int64_t deadline_ms) {

    while (true) {
        int rc = SSL_connect(ssl);
        if (1 == rc)
            return true;
        if (!wait_for_ssl(ssl, fd, rc, deadline_ms))
            return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool ssl_write_all(SSL *ssl, int fd, const uint8_t *buf, size_t len,
                          int64_t deadline_ms) {

    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > (size_t)INT_MAX)
            chunk = (size_t)INT_MAX;

        int rc = SSL_write(ssl, buf + sent, (int)chunk);
        if (rc > 0) {
            sent += (size_t)rc;
        } else if (!wait_for_ssl(ssl, fd, rc, deadline_ms)) {
            return false;
        }
    }
    return true;
}

/*----------------------------------------------------------------------------*/

/* Returns >0 bytes read, 0 on clean EOF, -1 on error/timeout. */
static ssize_t ssl_read_some(SSL *ssl, int fd, uint8_t *buf, size_t cap,
                             int64_t deadline_ms) {

    if (0 == cap)
        return 0;
    if (cap > (size_t)INT_MAX)
        cap = (size_t)INT_MAX;

    while (true) {
        int rc = SSL_read(ssl, buf, (int)cap);
        if (rc > 0)
            return (ssize_t)rc;

        int err = SSL_get_error(ssl, rc);
        if (SSL_ERROR_ZERO_RETURN == err)
            return 0;

        if (SSL_ERROR_WANT_READ == err || SSL_ERROR_WANT_WRITE == err) {
            if (!wait_for_ssl(ssl, fd, rc, deadline_ms))
                return -1;
            continue;
        }

        /* A TCP connection closed without a TLS close_notify is an error:
         * anybody on the way can close it, and a response which ends with
         * the connection was cut without notice. With a length (or chunks)
         * nothing is read behind the end. */
        return -1;
    }
}

/*----------------------------------------------------------------------------*/

typedef struct {
    int status_code;
    bool has_content_length;
    uint64_t content_length;
    bool chunked;
} ov_https_response_meta;

static bool parse_u64_strict(const char *s, size_t len, uint64_t *out) {

    if (!s || 0 == len || !out)
        return false;

    uint64_t val = 0;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i]))
            return false;
        uint64_t d = (uint64_t)(s[i] - '0');
        if (val > (UINT64_MAX - d) / 10ULL)
            return false;
        val = val * 10ULL + d;
    }

    *out = val;
    return true;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *find_bytes(const uint8_t *hay, size_t hay_len,
                                 const uint8_t *needle, size_t needle_len) {

    if (!hay || !needle || 0 == needle_len || hay_len < needle_len)
        return NULL;

    size_t limit = hay_len - needle_len;
    for (size_t i = 0; i <= limit; i++) {
        if (hay[i] == needle[0] &&
            0 == memcmp(hay + i, needle, needle_len))
            return hay + i;
    }
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool is_http_tchar(unsigned char c) {

    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
        (c >= 'a' && c <= 'z'))
        return true;

    switch (c) {
    case '!':
    case '#':
    case '$':
    case '%':
    case '&':
    case '\'':
    case '*':
    case '+':
    case '-':
    case '.':
    case '^':
    case '_':
    case '`':
    case '|':
    case '~':
        return true;
    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool check_regular_readable_file(const char *path) {

    if (!path || 0 == path[0])
        return false;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode);
    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parse_response_headers(const char *hdr, size_t hdr_len,
                                   ov_https_response_meta *meta) {

    if (!hdr || hdr_len < 12 || !meta)
        return false;

    memset(meta, 0, sizeof(*meta));

    /* Reject embedded NUL bytes and bare CR / LF anywhere in header block */
    for (size_t i = 0; i < hdr_len; i++) {
        unsigned char c = (unsigned char)hdr[i];
        if (0 == c)
            return false;
        if ('\r' == c) {
            if (i + 1 >= hdr_len || '\n' != hdr[i + 1])
                return false;
        } else if ('\n' == c) {
            if (0 == i || '\r' != hdr[i - 1])
                return false;
        }
    }

    const uint8_t *end = (const uint8_t *)hdr + hdr_len;
    const uint8_t *crlf =
        find_bytes((const uint8_t *)hdr, hdr_len, (const uint8_t *)"\r\n", 2);
    if (!crlf || crlf > end)
        return false;

    /* Status-Line: HTTP/1.x SP 3DIGIT ... */
    size_t line_len = (size_t)(crlf - (const uint8_t *)hdr);
    if (line_len < 12)
        return false;

    bool is_http_11 = (0 == memcmp(hdr, "HTTP/1.1 ", 9));
    bool is_http_10 = (0 == memcmp(hdr, "HTTP/1.0 ", 9));
    if (!is_http_11 && !is_http_10)
        return false;

    if (!isdigit((unsigned char)hdr[9]) || !isdigit((unsigned char)hdr[10]) ||
        !isdigit((unsigned char)hdr[11]))
        return false;

    if (line_len > 12 && ' ' != hdr[12])
        return false;

    meta->status_code =
        (hdr[9] - '0') * 100 + (hdr[10] - '0') * 10 + (hdr[11] - '0');

    const uint8_t *cur = crlf + 2;
    while (cur < end) {
        const uint8_t *next =
            find_bytes(cur, (size_t)(end - cur), (const uint8_t *)"\r\n", 2);
        if (!next || next > end)
            return false;

        if (next == cur)
            break;

        /* Reject obs-fold (RFC 9112 §5.2) */
        if (' ' == *cur || '\t' == *cur)
            return false;

        const uint8_t *colon = memchr(cur, ':', (size_t)(next - cur));
        if (!colon || colon == cur)
            return false;

        size_t name_len = (size_t)(colon - cur);
        /* RFC 9110 §5.6.2: header field-name must be a valid token (no CTLs,
         * no whitespace before ':', no delimiters) */
        for (size_t i = 0; i < name_len; i++) {
            if (!is_http_tchar(cur[i]))
                return false;
        }

        const char *val = (const char *)(colon + 1);
        const char *val_end = (const char *)next;
        for (const char *p = val; p < val_end; p++) {
            unsigned char c = (unsigned char)*p;
            if ((c < 0x20 && '\t' != c) || 0x7f == c)
                return false;
        }
        while (val < val_end && (' ' == *val || '\t' == *val))
            val++;
        while (val_end > val && (' ' == val_end[-1] || '\t' == val_end[-1]))
            val_end--;
        size_t val_len = (size_t)(val_end - val);

        if (14 == name_len &&
            0 == strncasecmp((const char *)cur, "Content-Length", 14)) {
            if (meta->has_content_length)
                return false;
            uint64_t parsed_cl = 0;
            if (!parse_u64_strict(val, val_len, &parsed_cl))
                return false;
            meta->has_content_length = true;
            meta->content_length = parsed_cl;
        } else if (17 == name_len &&
                   0 == strncasecmp((const char *)cur, "Transfer-Encoding",
                                    17)) {
            /* RFC 9112 §6.1: Transfer-Encoding is not defined for HTTP/1.0 */
            if (!is_http_11)
                return false;
            if (meta->chunked)
                return false;
            if (7 == val_len && 0 == strncasecmp(val, "chunked", 7)) {
                meta->chunked = true;
            } else {
                /* Unsupported transfer encoding */
                return false;
            }
        }

        cur = next + 2;
    }

    /* RFC 9112: reject conflicting Content-Length + Transfer-Encoding */
    if (meta->chunked && meta->has_content_length)
        return false;

    if (meta->has_content_length &&
        meta->content_length > OV_HTTPS_MAX_FILE_BYTES)
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

typedef struct {
    SSL *ssl;
    int fd;
    int64_t deadline_ms;
    uint8_t buf[OV_HTTPS_IO_BUF_SIZE];
    const uint8_t *data; // read next: buf, or what came with the headers
    size_t pos;
    size_t len;
    bool eof;
} ov_https_reader;

static bool reader_refill(ov_https_reader *r) {

    if (r->pos < r->len)
        return true;

    r->pos = 0;
    r->len = 0;

    if (r->eof)
        return false;

    ssize_t n =
        ssl_read_some(r->ssl, r->fd, r->buf, sizeof(r->buf), r->deadline_ms);
    if (n < 0)
        return false;
    if (0 == n) {
        r->eof = true;
        return false;
    }

    r->data = r->buf;
    r->len = (size_t)n;
    return true;
}

static bool reader_read_line(ov_https_reader *r, char *out, size_t cap,
                             size_t *out_len) {

    size_t n = 0;
    while (true) {
        if (!reader_refill(r))
            return false;

        uint8_t c = r->data[r->pos++];
        if (n + 1 >= cap)
            return false;
        out[n++] = (char)c;
        if (n >= 2 && out[n - 2] == '\r' && out[n - 1] == '\n') {
            out[n - 2] = '\0';
            if (out_len)
                *out_len = n - 2;
            return true;
        }
    }
}

static bool read_chunked_body(ov_https_reader *r, ov_https_write_ctx *wctx) {

    char line[256] = {0};

    while (true) {
        size_t line_len = 0;
        if (!reader_read_line(r, line, sizeof(line), &line_len))
            return false;

        /* Strip optional chunk extension after ';' */
        char *semi = strchr(line, ';');
        if (semi) {
            *semi = '\0';
            line_len = (size_t)(semi - line);
        }
        while (line_len > 0 &&
               (line[line_len - 1] == ' ' || line[line_len - 1] == '\t')) {
            line[--line_len] = '\0';
        }
        if (0 == line_len)
            return false;

        uint64_t chunk_size = 0;
        for (size_t i = 0; i < line_len; i++) {
            char c = line[i];
            uint64_t v = 0;
            if (c >= '0' && c <= '9')
                v = (uint64_t)(c - '0');
            else if (c >= 'a' && c <= 'f')
                v = (uint64_t)(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F')
                v = (uint64_t)(c - 'A') + 10;
            else
                return false;

            if (chunk_size > (OV_HTTPS_MAX_FILE_BYTES - v) / 16ULL)
                return false;
            chunk_size = (chunk_size << 4) | v;
        }

        if (0 == chunk_size) {
            /* Drain optional trailers until empty line */
            size_t trailers = 0;
            while (trailers < 128) {
                size_t tlen = 0;
                if (!reader_read_line(r, line, sizeof(line), &tlen))
                    return false;
                if (0 == tlen)
                    return true;
                trailers++;
            }
            return false;
        }

        uint64_t rem = chunk_size;
        while (rem > 0) {
            if (!reader_refill(r))
                return false;
            size_t avail = r->len - r->pos;
            size_t take = (rem < (uint64_t)avail) ? (size_t)rem : avail;
            if (!write_body_chunk(wctx, r->data + r->pos, take))
                return false;
            r->pos += take;
            rem -= (uint64_t)take;
        }

        /* Expect trailing CRLF after each chunk */
        size_t crlf_len = 0;
        if (!reader_read_line(r, line, sizeof(line), &crlf_len) ||
            0 != crlf_len)
            return false;
    }
}

/*----------------------------------------------------------------------------*/

/* Host and path of the URL for the log: its query MAY hold a token or
 * other credentials, which are not to be found in a log. */
static void url_for_log(const ov_https_url *url, char *out, size_t size) {

    if (!url || !out || (0 == size))
        return;

    size_t path_len = strcspn(url->target, "?");
    if (path_len > INT_MAX)
        path_len = INT_MAX;

    snprintf(out, size, "%s%.*s", url->host_header, (int)path_len, url->target);
}

/*----------------------------------------------------------------------------*/

static bool https_get(const char *ssl_authority, const char *url_string,
                      const char *dest_path) {

    char file[PATH_MAX] = {0};
    char tmp_file[PATH_MAX] = {0};

    int fd = -1;
    SSL_CTX *ctx = NULL;
    SSL *ssl = NULL;
    FILE *fp = NULL;
    int tmp_fd = -1;
    uint8_t *hdr_buf = NULL;

    if (!ssl_authority || !url_string || !dest_path)
        goto error;
    if (0 == ssl_authority[0] || 0 == url_string[0] || 0 == dest_path[0])
        goto error;

    ov_https_url url;
    if (!parse_https_url(url_string, &url))
        goto error;

    char where[sizeof(url.host_header) + sizeof(url.target)] = {0};
    url_for_log(&url, where, sizeof(where));

    int r = snprintf(file, sizeof(file), "%s/%s", dest_path, url.filename);
    if (r <= 0 || (size_t)r >= sizeof(file))
        goto error;

    r = snprintf(tmp_file, sizeof(tmp_file), "%s/.ov_dl_XXXXXX", dest_path);
    if (r <= 0 || (size_t)r >= sizeof(tmp_file))
        goto error;

    if (!ov_dir_tree_create(dest_path))
        goto error;

    ERR_clear_error();

    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx)
        goto error;

    if (1 != SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION)) {
        ov_log_error("Failed to set minimum TLS version.");
        goto error;
    }

    if (!ov_pqc_configure_tls_ctx(ctx)) {
        ov_log_error("Failed to configure TLS PQC groups.");
        goto error;
    }

    if (!check_regular_readable_file(ssl_authority)) {
        ov_log_error("CA certificate path is not a readable regular file: %s",
                     ssl_authority);
        goto error;
    }

    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    if (1 != SSL_CTX_load_verify_locations(ctx, ssl_authority, NULL)) {
        ov_log_error("Failed to load CA certificate %s", ssl_authority);
        goto error;
    }

    int64_t start_ms = monotonic_ms();
    int64_t connect_deadline = start_ms + OV_HTTPS_CONNECT_TIMEOUT_MS;
    int64_t total_deadline = start_ms + OV_HTTPS_TOTAL_TIMEOUT_MS;

    fd = connect_with_timeout(url.host, url.port, connect_deadline);
    if (fd < 0)
        goto error;

    ssl = SSL_new(ctx);
    if (!ssl)
        goto error;

    X509_VERIFY_PARAM *vparam = SSL_get0_param(ssl);
    if (!vparam)
        goto error;

    X509_VERIFY_PARAM_set_hostflags(vparam,
                                    X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    if (url.is_ip) {
        if (1 != X509_VERIFY_PARAM_set1_ip_asc(vparam, url.host))
            goto error;
    } else {
        if (1 != X509_VERIFY_PARAM_set1_host(vparam, url.host,
                                             strlen(url.host)))
            goto error;
        if (1 != SSL_set_tlsext_host_name(ssl, url.host))
            goto error;
    }

    if (1 != SSL_set_fd(ssl, fd))
        goto error;

    ov_log_debug("Downloading securely from %s...", where);

    if (!ssl_connect_bounded(ssl, fd, connect_deadline)) {
        ov_log_error("TLS handshake failed for %s", where);
        goto error;
    }

    X509 *peer_cert = SSL_get1_peer_certificate(ssl);
    long verify_res = SSL_get_verify_result(ssl);
    if (!peer_cert || X509_V_OK != verify_res) {
        if (peer_cert)
            X509_free(peer_cert);
        ov_log_error("TLS certificate verification failed for %s (%ld)", where,
                     verify_res);
        goto error;
    }
    X509_free(peer_cert);

    char req[sizeof(url.target) + sizeof(url.host_header) + 128];
    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "Connection: close\r\n"
                           "\r\n",
                           url.target, url.host_header);
    if (req_len <= 0 || (size_t)req_len >= sizeof(req))
        goto error;

    if (!ssl_write_all(ssl, fd, (const uint8_t *)req, (size_t)req_len,
                       total_deadline)) {
        ov_log_error("Failed to send HTTPS request to %s", where);
        goto error;
    }

    /* Read HTTP response headers (bounded to OV_HTTPS_MAX_HEADER_BYTES) */
    hdr_buf = calloc(1, OV_HTTPS_MAX_HEADER_BYTES + 1);
    if (!hdr_buf)
        goto error;

    size_t hdr_have = 0;
    size_t hdr_end = 0;
    bool found_hdr_end = false;
    size_t interim = 0;
    ov_https_response_meta meta;

    while (!found_hdr_end) {
        if (hdr_have >= OV_HTTPS_MAX_HEADER_BYTES) {
            ov_log_error("HTTPS response headers exceed limit for %s", where);
            goto error;
        }

        ssize_t n = ssl_read_some(ssl, fd, hdr_buf + hdr_have,
                                  OV_HTTPS_MAX_HEADER_BYTES - hdr_have,
                                  total_deadline);
        if (n <= 0) {
            ov_log_error("Failed to read HTTPS response headers from %s",
                         where);
            goto error;
        }

        hdr_have += (size_t)n;
        hdr_buf[hdr_have] = '\0';

        const uint8_t *sep =
            find_bytes(hdr_buf, hdr_have, (const uint8_t *)"\r\n\r\n", 4);
        while (sep && !found_hdr_end) {

            hdr_end = (size_t)(sep - hdr_buf) + 4;

            if (!parse_response_headers((const char *)hdr_buf, hdr_end,
                                        &meta)) {
                ov_log_error("Malformed HTTPS response headers from %s", where);
                goto error;
            }

            /* An interim response (e.g. 103), the one to the request follows
             * (RFC 9110 15.2). Nothing was asked to be switched to (101). */
            if ((100 > meta.status_code) || (199 < meta.status_code) ||
                (101 == meta.status_code)) {
                found_hdr_end = true;
                break;
            }

            if (OV_HTTPS_MAX_INTERIM < ++interim) {
                ov_log_error("Too many interim HTTPS responses from %s", where);
                goto error;
            }

            hdr_have -= hdr_end;
            memmove(hdr_buf, hdr_buf + hdr_end, hdr_have);
            hdr_buf[hdr_have] = '\0';
            sep = find_bytes(hdr_buf, hdr_have, (const uint8_t *)"\r\n\r\n", 4);
        }
    }

    if (meta.status_code < 200 || meta.status_code > 299) {
        ov_log_error("Download failed with HTTP status %d", meta.status_code);
        goto error;
    }

    /* Open atomic temp file only after HTTP 2xx verified */
    tmp_fd = mkstemp(tmp_file);
    if (tmp_fd < 0)
        goto error;

    (void)fchmod(tmp_fd, 0600);
    fp = fdopen(tmp_fd, "wb");
    if (!fp) {
        close(tmp_fd);
        tmp_fd = -1;
        goto error_remove;
    }
    tmp_fd = -1;

    ov_https_write_ctx wctx = {.fp = fp,
                               .written = 0,
                               .max_bytes = (size_t)OV_HTTPS_MAX_FILE_BYTES,
                               .overflow = false};

    size_t initial_body_len = hdr_have - hdr_end;
    const uint8_t *initial_body = hdr_buf + hdr_end;
    bool body_ok = false;

    if (meta.chunked) {
        ov_https_reader reader;
        memset(&reader, 0, sizeof(reader));
        reader.ssl = ssl;
        reader.fd = fd;
        reader.deadline_ms = total_deadline;

        // whatever was received together with the headers comes first
        reader.data = initial_body;
        reader.len = initial_body_len;
        body_ok = read_chunked_body(&reader, &wctx);
    } else if (meta.has_content_length) {
        uint64_t rem = meta.content_length;
        size_t take = (rem < (uint64_t)initial_body_len)
                          ? (size_t)rem
                          : initial_body_len;
        body_ok = write_body_chunk(&wctx, initial_body, take);
        rem -= (uint64_t)take;

        uint8_t io_buf[OV_HTTPS_IO_BUF_SIZE];
        while (body_ok && rem > 0) {
            size_t want =
                (rem < (uint64_t)sizeof(io_buf)) ? (size_t)rem : sizeof(io_buf);
            ssize_t n = ssl_read_some(ssl, fd, io_buf, want, total_deadline);
            if (n <= 0) {
                body_ok = false;
                break;
            }
            body_ok = write_body_chunk(&wctx, io_buf, (size_t)n);
            rem -= (uint64_t)n;
        }
    } else {
        body_ok = write_body_chunk(&wctx, initial_body, initial_body_len);

        uint8_t io_buf[OV_HTTPS_IO_BUF_SIZE];
        while (body_ok) {
            ssize_t n =
                ssl_read_some(ssl, fd, io_buf, sizeof(io_buf), total_deadline);
            if (0 == n)
                break;
            if (n < 0) {
                body_ok = false;
                break;
            }
            body_ok = write_body_chunk(&wctx, io_buf, (size_t)n);
        }
    }

    (void)SSL_shutdown(ssl);
    SSL_free(ssl);
    ssl = NULL;
    close(fd);
    fd = -1;
    SSL_CTX_free(ctx);
    ctx = NULL;
    free(hdr_buf);
    hdr_buf = NULL;

    bool write_ok =
        body_ok && (!wctx.overflow) && (0 == fflush(fp)) &&
        (0 == fsync(fileno(fp)));
    if (0 != fclose(fp))
        write_ok = false;
    fp = NULL;

    if (!write_ok) {
        ov_log_error("Failed to download/write %s", file);
        goto error_remove;
    }

    if (0 != rename(tmp_file, file)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to install downloaded file %s: %s", file,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error_remove;
    }

    (void)ov_dir_sync(dest_path);

    ov_log_info("Download complete! Saved as %s", file);
    return true;

error_remove:
    if (fp) {
        fclose(fp);
        fp = NULL;
    }
    if (tmp_file[0])
        unlink(tmp_file);
error:
    ERR_clear_error();
    if (ssl)
        SSL_free(ssl);
    if (fd >= 0)
        close(fd);
    if (ctx)
        SSL_CTX_free(ctx);
    free(hdr_buf);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_https_get(const char *ssl_authority, const char *url_string,
                  const char *dest_path) {

#ifdef SO_NOSIGPIPE

    return https_get(ssl_authority, url_string, dest_path);

#else

    /* A server which closes the connection early is an error, and not the end
     * of a process which does not ignore SIGPIPE */

    sigset_t sigpipe, former, pending;

    sigemptyset(&sigpipe);
    sigaddset(&sigpipe, SIGPIPE);

    if (0 != pthread_sigmask(SIG_BLOCK, &sigpipe, &former))
        return false;

    sigemptyset(&pending);
    sigpending(&pending);
    const bool was_pending = (1 == sigismember(&pending, SIGPIPE));

    const bool ok = https_get(ssl_authority, url_string, dest_path);

    if (!was_pending) {
        /* Use non-blocking sigtimedwait() rather than blocking sigwait(): in a
         * multithreaded process another thread may consume a process-directed
         * SIGPIPE before we do. */
        struct timespec zero = {0};
        while ((0 > sigtimedwait(&sigpipe, NULL, &zero)) && (EINTR == errno))
            ;
    }

    pthread_sigmask(SIG_SETMASK, &former, NULL);
    return ok;

#endif
}
