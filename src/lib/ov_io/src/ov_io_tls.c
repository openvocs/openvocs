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

#include <signal.h>
#include <time.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

#ifdef SO_NOSIGPIPE

static int tls_ssl_write(SSL *ssl, const void *buf, int num) {
    return SSL_write(ssl, buf, num);
}

static int tls_ssl_accept(SSL *ssl) {
    return SSL_accept(ssl);
}

static int tls_ssl_connect(SSL *ssl) {
    return SSL_connect(ssl);
}

static int tls_ssl_read(SSL *ssl, void *buf, int num) {
    return SSL_read(ssl, buf, num);
}

#else

typedef struct {
    sigset_t sigpipe;
    sigset_t former;
    bool was_pending;
    bool active;
} TlsSigpipeGuard;

static TlsSigpipeGuard tls_sigpipe_block(void) {

    TlsSigpipeGuard guard = {0};

    sigemptyset(&guard.sigpipe);
    sigaddset(&guard.sigpipe, SIGPIPE);

    if (0 != pthread_sigmask(SIG_BLOCK, &guard.sigpipe, &guard.former))
        return guard;

    sigset_t pending;
    sigemptyset(&pending);
    sigpending(&pending);
    guard.was_pending = (1 == sigismember(&pending, SIGPIPE));
    guard.active = true;
    return guard;
}

static void tls_sigpipe_unblock(const TlsSigpipeGuard *guard) {

    if (!guard || !guard->active)
        return;

    int saved_errno = errno;

    if (!guard->was_pending) {
        struct timespec zero = {0};
        while ((0 > sigtimedwait(&guard->sigpipe, NULL, &zero)) &&
               (EINTR == errno))
            ;
    }

    pthread_sigmask(SIG_SETMASK, &guard->former, NULL);
    errno = saved_errno;
}

static int tls_ssl_write(SSL *ssl, const void *buf, int num) {
    TlsSigpipeGuard guard = tls_sigpipe_block();
    int r = SSL_write(ssl, buf, num);
    tls_sigpipe_unblock(&guard);
    return r;
}

static int tls_ssl_accept(SSL *ssl) {
    TlsSigpipeGuard guard = tls_sigpipe_block();
    int r = SSL_accept(ssl);
    tls_sigpipe_unblock(&guard);
    return r;
}

static int tls_ssl_connect(SSL *ssl) {
    TlsSigpipeGuard guard = tls_sigpipe_block();
    int r = SSL_connect(ssl);
    tls_sigpipe_unblock(&guard);
    return r;
}

static int tls_ssl_read(SSL *ssl, void *buf, int num) {
    TlsSigpipeGuard guard = tls_sigpipe_block();
    int r = SSL_read(ssl, buf, num);
    tls_sigpipe_unblock(&guard);
    return r;
}

#endif

/*----------------------------------------------------------------------------*/

static bool check_regular_readable_file(const char *path, bool is_private_key) {

    if (!path || (0 == path[0]))
        return false;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st));
    close(fd);

    if (!ok)
        return false;

    if (!S_ISREG(st.st_mode)) {
        ov_log_error("Path %s is not a regular file", path);
        return false;
    }

    if (is_private_key && (0 != (st.st_mode & 0077))) {
        ov_log_warning(
            "Private key %s has overly permissive mode %04o "
            "(group/world accessible)",
            path, (unsigned int)(st.st_mode & 0777));
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool check_readable_dir(const char *path) {

    if (!path || (0 == path[0]))
        return false;

    struct stat st = {0};
    if (0 != stat(path, &st))
        return false;

    if (!S_ISDIR(st.st_mode)) {
        ov_log_error("Path %s is not a directory", path);
        return false;
    }

    if (0 != access(path, R_OK | X_OK))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool parse_sni_extension(const unsigned char *str, size_t str_len,
                                const uint8_t **hostname,
                                size_t *hostname_length) {

    if (!str || (str_len < 5) || !hostname || !hostname_length)
        return false;

    /* RFC 6066 Section 3:
     *   uint16 server_name_list_length
     *   uint8  name_type (0 = host_name)
     *   uint16 host_name_length
     *   opaque host_name[host_name_length]
     */
    size_t list_len = ((size_t)str[0] << 8) | (size_t)str[1];
    if ((list_len < 3) || (list_len + 2 != str_len))
        return false;

    if (TLSEXT_NAMETYPE_host_name != str[2])
        return false;

    size_t name_len = ((size_t)str[3] << 8) | (size_t)str[4];
    if ((0 == name_len) || (name_len + 3 != list_len))
        return false;

    const unsigned char *name = str + 5;
    for (size_t i = 0; i < name_len; i++) {
        unsigned char c = name[i];
        if ((c <= 0x20) || (c >= 0x7f) || ('/' == c) || ('\\' == c))
            return false;
    }

    *hostname = (const uint8_t *)name;
    *hostname_length = name_len;
    return true;
}

/*----------------------------------------------------------------------------*/

static int tls_client_hello_callback(SSL *ssl, int *al, void *arg) {

    /* This function provides SNI for multiple secure domains.
     *
     * It will use the hostname provided by the SSL client hello.
     * If no hostname was used by the client, some fallback is implemented,
     * to use the standard domain of the instance.
     * If no hostname is used and no standard domain is set,
     * the function will use the first domain configured.
     *
     * If some hostname is used, but the hostname is NOT known (configured)
     * the handshake will be stopped. */

    ov_io *base = ov_io_cast(arg);
    if (!base)
        goto error;

    /*
            Example from dump of browser request to https://openvocs.test:12345

             0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F  10 20
                17       13 o  p  e  n  v  o  c  s  .  t  e  s  t
             00 10 00 00 0d 6f 70 65 6e 76 6f 63 73 2e 74 65 73 74
             ^  ^     ^  ^  ^
             |  |     |  |  content ( == openvocs.test )
             |  |     |  length ( 8 bit == 13 )
             |  |     name type ( 0 == hostname )
             |  length ( 16 bit == 17 )
             type ( 8 bit SNI == 0 )

             0                   1                   2                   3
             0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
            |     TYPE      |         List Length             |   NAME-TYPE |
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
            | ContentLength |      Content (variable length 0 .. 255)       |
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
            | next NAME-TYPE| ContentLength |         next Content          |
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

            All lengths are in network byte order (RFC 8446).

            For our use case this may be important if more than one Servername
            is included, but we do not support this yet, so we do not check
            the whole buffer, but the first element of the Servernamelist.

            Here the length is given in ONE byte at start[4]
    */

    const unsigned char *str = NULL;
    size_t str_len = 0;

    ov_domain *domain = NULL;

    if (0 == SSL_client_hello_get0_ext(ssl, TLSEXT_TYPE_server_name, &str,
                                       &str_len)) {

        /* In case the header extension for host name is NOT set,
         * the default certificate of the configured domains will be used.
         *
         * This will allow access to e.g. https://127.0.0.1:12345 with some
         * certificate response for local tests or in general IP address based
         * access to the default domain of some webserver. */

        if (0 == base->domain.size)
            goto error;

        if (-1 == base->domain.default_domain) {
            domain = &base->domain.array[0];
        } else {
            domain = &base->domain.array[base->domain.default_domain];
        }

    } else {

        /* Perform SNI */

        const uint8_t *hostname = NULL;
        size_t hostname_length = 0;

        if (!parse_sni_extension(str, str_len, &hostname, &hostname_length))
            goto error;

        for (size_t i = 0; i < base->domain.size; i++) {

            if (base->domain.array[i].config.name.length != hostname_length)
                continue;

            if (0 == strncasecmp(
                         (const char *)hostname,
                         (const char *)base->domain.array[i].config.name.start,
                         hostname_length)) {
                domain = &base->domain.array[i];
                break;
            }
        }

        /*  If some SNI is present and the domain is not enabled.
         *  the handshake will be stopped. */

        if (!domain)
            goto error;
    }

    // (no default domain: nothing to answer with)
    if (!domain)
        goto error;

    if (SSL_get_SSL_CTX(ssl) != domain->context.tls) {

        if (!SSL_set_SSL_CTX(ssl, domain->context.tls))
            goto error;

        /* The certificate is the one of the domain now, but not the groups: a
         * domain of the policy strict was served without PQC, with the policy
         * of whichever domain the connection was created with. (The version
         * is TLS 1.3 for each of them, whatever the policy.) */

        if (!ov_pqc_configure_tls_ssl_with_policy(ssl, domain->config.pqc)) {
            if (al)
                *al = SSL_AD_INTERNAL_ERROR;
            return SSL_CLIENT_HELLO_ERROR;
        }
    }

    return SSL_CLIENT_HELLO_SUCCESS;

error:
    if (al)
        *al = SSL_AD_UNRECOGNIZED_NAME;
    return SSL_CLIENT_HELLO_ERROR;
}

/*----------------------------------------------------------------------------*/

static bool tls_init_context(ov_io *base, ov_domain *domain) {

    if (!base || !domain)
        goto error;

    if (!domain->context.tls) {
        ov_log_error("TLS context for |%.*s| not set",
                     (int)domain->config.name.length,
                     domain->config.name.start);
        goto error;
    }

    SSL_CTX_set_client_hello_cb(domain->context.tls, tls_client_hello_callback,
                                base);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool load_domains(ov_io *self) {

    OV_ASSERT(self);

    /* Load domains */
    if (!ov_domain_load(self->config.domain.path, &self->domain.size,
                        &self->domain.array)) {
        ov_log_error("failed to load domains from %s",
                     self->config.domain.path);
        goto error;
    }

    self->domain.default_domain = -1;

    /* Init additional (specific) SSL functions in domain context */
    for (size_t i = 0; i < self->domain.size; i++) {

        if (!tls_init_context(self, &self->domain.array[i]))
            goto error;

        if (self->domain.array[i].config.is_default) {

            if (-1 != self->domain.default_domain) {
                ov_log_error("more than ONE domain configured as default");
                goto error;
            }

            self->domain.default_domain = (ssize_t)i;
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void log_ssl_error(const char *where, int socket) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};

    unsigned long errorcode = ERR_get_error();
    ERR_error_string_n(errorcode, errorstring, OV_SSL_ERROR_STRING_BUFFER_SIZE);

    // nothing of this error is left for the next call of SSL_get_error
    ERR_clear_error();

    ov_log_debug("SSL_ERROR_SSL %s at socket %i (%s)", errorstring, socket,
                 where);

    return;
}

/*----------------------------------------------------------------------------*/

/* The peer of an accepted connection authenticated itself with a certificate
 * of the configured client CA (ssl.ca.client_ca). */
static bool client_certificate_verified(const SSL *ssl) {

    if (!ssl)
        return false;

    const int required = SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT;
    if ((required != (SSL_get_verify_mode(ssl) & required)) ||
        (X509_V_OK != SSL_get_verify_result(ssl)))
        return false;

    // without a certificate the result is X509_V_OK as well
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    X509 *cert = SSL_get1_peer_certificate(ssl);
#else
    X509 *cert = SSL_get_peer_certificate(ssl);
#endif
    if (!cert)
        return false;

    X509_free(cert);
    return true;
}

/*----------------------------------------------------------------------------*/

/* One step of the handshake of an accepted connection, with conn->lock held.
 * The connection is NOT closed here. */
static HandshakeState tls_perform_handshake(ov_io *self, Connection *conn,
                                            bool *want_write) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(want_write);

    int n = 0, r = 0;

    ERR_clear_error();
    errno = 0;

    r = tls_ssl_accept(conn->tls.ssl);

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if (1 == r) {

        const char *hostname =
            SSL_get_servername(conn->tls.ssl, TLSEXT_NAMETYPE_host_name);

        conn->tls.sni_present = (NULL != hostname);

        if (!hostname) {

            if (0 != conn->config.ssl.certificate.cert[0]) {

                const char *src = (0 != conn->config.ssl.domain[0])
                                      ? conn->config.ssl.domain
                                      : "unknown";
                if (!ov_string_copy(conn->domain, (char *)src, PATH_MAX))
                    return OV_IO_HANDSHAKE_FAILED;

            } else if (0 >= self->domain.size) {

                ov_string_copy(conn->domain, "unknown", PATH_MAX);

            } else {

                size_t id = 0;

                if (-1 != self->domain.default_domain)
                    id = (size_t)self->domain.default_domain;

                if (!ov_string_copy(
                        conn->domain,
                        (char *)self->domain.array[id].config.name.start,
                        PATH_MAX))
                    return OV_IO_HANDSHAKE_FAILED;
            }

        } else {

            if (!ov_string_copy(conn->domain, (char *)hostname, PATH_MAX))
                return OV_IO_HANDSHAKE_FAILED;

            for (char *p = conn->domain; *p; p++) {
                if ((*p >= 'A') && (*p <= 'Z'))
                    *p = (char)(*p + ('a' - 'A'));
            }
        }

        conn->tls.peer_verified = client_certificate_verified(conn->tls.ssl);
        conn->tls.handshaked = true;
        return OV_IO_HANDSHAKE_DONE;
    }

    n = SSL_get_error(conn->tls.ssl, r);

    switch (n) {

    case SSL_ERROR_WANT_WRITE:
        *want_write = true;
        return OV_IO_HANDSHAKE_AGAIN;

    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_CONNECT:
    case SSL_ERROR_WANT_ACCEPT:
    case SSL_ERROR_WANT_X509_LOOKUP:
    case SSL_ERROR_WANT_ASYNC:
    case SSL_ERROR_WANT_ASYNC_JOB:
    case SSL_ERROR_WANT_CLIENT_HELLO_CB:
        /* return to loop to try again */
        return OV_IO_HANDSHAKE_AGAIN;

    case SSL_ERROR_SYSCALL:

        if ((r < 0) && ((EAGAIN == errno) || (EINTR == errno)))
            return OV_IO_HANDSHAKE_AGAIN;

        break;

    case SSL_ERROR_SSL:

        log_ssl_error("handshake", conn->socket);

        /* in case of some SSL_ERROR we cannot send the shutdown */
        SSL_free(conn->tls.ssl);
        conn->tls.ssl = NULL;
        break;

    default:
        // SSL_ERROR_ZERO_RETURN: connection close
        break;
    }

    return OV_IO_HANDSHAKE_FAILED;
}

/*----------------------------------------------------------------------------*/

/* One step of the TLS handshake of a connection.
 *
 * @returns false if the handshake failed. The connection is NOT closed (and
 * conn valid) in either case: io_stream_ssl went on with the lock of the
 * connection which the handshake had freed. */
static bool tls_handshake(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    HandshakeState state = OV_IO_HANDSHAKE_FAILED;
    bool want_write = false;

    /* Waits for the lock (fails only for a misuse). Once skipped while the
     * lock was busy: a flush reported success without sending, and data
     * OpenSSL had buffered waited for the next input of the peer. */
    if (!ov_thread_lock_lock(&conn->lock))
        return true;

    if (!conn->tls.ssl) {

        state = OV_IO_HANDSHAKE_FAILED;

    } else if (OV_IO_CLIENT_CONNECTION == conn->type) {

        state = tls_perform_client_handshake(conn, &want_write);

    } else {

        state = tls_perform_handshake(self, conn, &want_write);
    }

    ov_thread_lock_unlock(&conn->lock);

    switch (state) {

    case OV_IO_HANDSHAKE_FAILED:
        peer_reason(conn, OV_IO_PEER_REASON_TLS);
        return false;

    case OV_IO_HANDSHAKE_AGAIN:
        return set_events(self, conn, want_write);

    case OV_IO_HANDSHAKE_DONE:
        break;
    }

    // a HTTPS connection has to send its first request in addition
    if (OV_IO_WEB_CONNECTION != conn->type)
        conn->established = true;

    // what was sent during the handshake is waiting
    return set_events(self, conn, out_pending(conn));
}

/*----------------------------------------------------------------------------*/

/* Write what is queued, until TLS takes no more.
 *
 * @returns false if the connection is broken. The connection is NOT closed
 * here. */
OV_IO_INTERNAL bool tls_flush(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    bool result = true;
    bool done = false;

    /* Waits for the lock (fails only for a misuse). Once skipped while the
     * lock was busy: a flush reported success without sending, and data
     * OpenSSL had buffered waited for the next input of the peer. */
    if (!ov_thread_lock_lock(&conn->lock))
        return true;

    size_t file_budget = OV_IO_HTTP_STREAM_BURST;

    /* Bytes the socket took, to tell if the peer takes the output: the
     * same rule as for plain TCP (see stream_flush), for the idle and
     * stall limits and for a flush before the close (see
     * check_connection_timeout). A buffer written by SSL_write is not the
     * measure: it is several records, of which a slow peer MAY take one
     * at a time. */
    BIO *wbio = conn->tls.ssl ? SSL_get_wbio(conn->tls.ssl) : NULL;
    const uint64_t written = wbio ? BIO_number_written(wbio) : 0;

    while (!done) {

        if (!conn->tls.ssl) {
            result = false;
            break;
        }

        if (!conn->io_data.out.buffer)
            conn->io_data.out.buffer =
                ov_list_queue_pop(conn->io_data.out.queue);

        if (!conn->io_data.out.buffer && conn->io_data.file_stream.active) {

            int pumped = connection_file_stream_pump(conn, &file_budget);
            if (pumped < 0) {
                result = false;
                break;
            }

            if (pumped > 0) {
                conn->io_data.out.buffer =
                    ov_list_queue_pop(conn->io_data.out.queue);
            } else if (conn->io_data.file_stream.active) {
                result = set_events(self, conn, true);
                break;
            }
        }

        ov_buffer *buffer = conn->io_data.out.buffer;

        if (!buffer) {

            /* all sent, no more interest in outgoing readiness. But for a
             * connection which is paused: the next event goes on with its
             * input, see tls_event. */
            conn->io_data.out.bytes = 0;
            conn->out_stall_since_usec = 0;
            result = set_events(self, conn, conn->io_data.in_paused);
            break;
        }

        if ((0 == buffer->length) || (buffer->length > INT_MAX)) {

            // SSL_write of nothing is undefined
            conn->io_data.out.buffer = ov_buffer_free(buffer);
            continue;
        }

        ERR_clear_error();
        errno = 0;

        /* A retry is done with the same buffer at the same place, as
         * SSL_write requires. */

        int bytes =
            tls_ssl_write(conn->tls.ssl, buffer->start, (int)buffer->length);

        if (bytes > 0) {

            // all of it or nothing, SSL_MODE_ENABLE_PARTIAL_WRITE is not set

            if (conn->io_data.out.bytes >= buffer->length)
                conn->io_data.out.bytes -= buffer->length;

            conn->io_data.out.buffer = ov_buffer_free(buffer);
            continue;
        }

        int n = SSL_get_error(conn->tls.ssl, bytes);

        switch (n) {

        case SSL_ERROR_NONE:
        case SSL_ERROR_WANT_WRITE:
            /* Ensure writable polling is active (it may have been paused by a
             * prior SSL_ERROR_WANT_READ) so outbound data never stalls. */
            set_events(self, conn, true);
            done = true;
            break;

        case SSL_ERROR_WANT_READ:
            /* pause writable polling until peer sends data to avoid CPU
             * spin. The input is needed for the output to go on. */
            conn->io_data.in_paused = false;
            set_events(self, conn, false);
            done = true;
            break;

        case SSL_ERROR_WANT_CONNECT:
        case SSL_ERROR_WANT_ACCEPT:
        case SSL_ERROR_WANT_X509_LOOKUP:
        case SSL_ERROR_WANT_ASYNC:
        case SSL_ERROR_WANT_ASYNC_JOB:
        case SSL_ERROR_WANT_CLIENT_HELLO_CB:
            ov_log_error("SSL return %i? Should never happen here", n);
            done = true;
            break;

        case SSL_ERROR_SYSCALL:

            if ((bytes < 0) && ((EAGAIN == errno) || (EWOULDBLOCK == errno) ||
                                (EINTR == errno))) {
                set_events(self, conn, true);
                done = true;
                break;
            }

            {
                char errbuf[128] = {0};
                ov_log_debug("SSL_ERROR_SYSCALL %d | %s - closing %i", errno,
                             ov_arch_strerror(errno, errbuf, sizeof(errbuf)),
                             conn->socket);
            }

            result = false;
            done = true;
            break;

        case SSL_ERROR_SSL:

            log_ssl_error("write", conn->socket);

            // no shutdown after this error
            SSL_free(conn->tls.ssl);
            conn->tls.ssl = NULL;

            result = false;
            done = true;
            break;

        default:
            // SSL_ERROR_ZERO_RETURN: connection close
            result = false;
            done = true;
            break;
        }
    }

    // (the BIO is gone with a TLS which was freed above)
    if (conn->tls.ssl && wbio && (BIO_number_written(wbio) != written)) {
        conn->last_update_usec = ov_time_get_current_time_usecs();
        conn->out_stall_since_usec = 0;
    }

    ov_thread_lock_unlock(&conn->lock);
    return result;
}

/*----------------------------------------------------------------------------*/

/* Read once.
 *
 * @returns 1 with *bytes set if something was read, 0 if nothing is to be
 * read now, -1 if the connection is closed or broken. The connection is NOT
 * closed here. */
static int tls_read(Connection *conn, uint8_t *buffer, size_t size,
                    size_t *bytes) {

    OV_ASSERT(conn);
    OV_ASSERT(buffer);
    OV_ASSERT(bytes);

    int result = -1;

    /* Waits for the lock (fails only for a misuse). Once skipped while the
     * lock was busy: a flush reported success without sending, and data
     * OpenSSL had buffered waited for the next input of the peer. */
    if (!ov_thread_lock_lock(&conn->lock))
        return 0;

    if (!conn->tls.ssl)
        goto done;

    ERR_clear_error();
    errno = 0;

    int r = tls_ssl_read(conn->tls.ssl, buffer, (int)size);

    if (r > 0) {

        *bytes = (size_t)r;
        result = 1;
        goto done;
    }

    int n = SSL_get_error(conn->tls.ssl, r);

    switch (n) {

    case SSL_ERROR_WANT_WRITE:
        conn->tls.read_wants_write = true;
        set_events(conn->io, conn, true);
        result = 0;
        break;

    case SSL_ERROR_NONE:
    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_CONNECT:
    case SSL_ERROR_WANT_ACCEPT:
    case SSL_ERROR_WANT_X509_LOOKUP:
        result = 0;
        break;

    case SSL_ERROR_SYSCALL:

        if ((r < 0) && ((EAGAIN == errno) || (EWOULDBLOCK == errno) ||
                        (EINTR == errno))) {
            result = 0;
            break;
        }

        // without errno: the peer closed without a TLS shutdown

        {
            char errbuf[128] = {0};
            ov_log_debug("SSL_ERROR_SYSCALL %d | %s - closing %i", errno,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)),
                         conn->socket);
        }
        break;

    case SSL_ERROR_SSL:

        log_ssl_error("read", conn->socket);

        // no shutdown after this error
        SSL_free(conn->tls.ssl);
        conn->tls.ssl = NULL;
        break;

    default:
        // SSL_ERROR_ZERO_RETURN: connection close
        ov_log_debug("SSL returned close at %i", conn->socket);
        break;
    }

done:
    ov_thread_lock_unlock(&conn->lock);
    return result;
}

/*----------------------------------------------------------------------------*/

/* An event of a connection which is closed once its output is sent.
 *
 * @returns false if the connection is to be closed now: all is sent, or
 * the peer is gone. The connection is NOT closed here. */
static bool tls_flush_before_close(ov_io *self, Connection *conn, uint8_t events) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    /* A close with input is no reason to stop: some loops report the end
     * of the input of a peer this way (kqueue, poll of macOS), which MAY
     * read still. One without input, or after the end of the input, is. */
    if ((events & OV_EVENT_IO_ERR) ||
        ((events & OV_EVENT_IO_CLOSE) &&
         (!(events & OV_EVENT_IO_IN) || conn->io_data.in_eof)))
        return false;

    /* Input is not wanted any more, but it has to be taken: the socket
     * stays readable otherwise and the loop called this again and again
     * without a pause, and a write of TLS which waits for input of the
     * peer never got it. */
    if ((events & OV_EVENT_IO_IN) && !conn->io_data.in_eof) {

        /* With a close all of the input is taken (the peer sends no more,
         * it ends), to tell the end of the input from a peer which is
         * gone: a loop MAY report a close once only. */
        const bool all = (0 != (events & OV_EVENT_IO_CLOSE));
        const size_t max_reads = all ? 64 : 16;

        for (size_t i = 0; i < max_reads; i++) {

            uint8_t discard[4096];
            size_t bytes = 0;

            int r = tls_read(conn, discard, sizeof(discard), &bytes);

            if (r < 0) {

                /* The peer closed TLS: it is done sending, but MAY wait
                 * for the output (a request, then its close notify), so
                 * the flush goes on. Closed here, the peer got a part of
                 * it only. An end of the input without the close of TLS
                 * counts as one (SSL_OP_IGNORE_UNEXPECTED_EOF), any other
                 * failure is a broken connection. */
                if (!conn->tls.ssl || !(SSL_get_shutdown(conn->tls.ssl) &
                                        SSL_RECEIVED_SHUTDOWN))
                    return false;

                conn->io_data.in_eof = true;
                break;
            }

            if (0 == r)
                break;

            if (!all && (!conn->tls.ssl || !SSL_has_pending(conn->tls.ssl)))
                break;
        }

        if (all && !conn->io_data.in_eof)
            return false;
    }

    // a peer which is gone is found by the write
    if (!tls_flush(self, conn) || !out_pending(conn))
        return false;

    // no input any more, see set_events
    if (conn->io_data.in_eof &&
        !set_events(self, conn, conn->io_data.out_enabled))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

/* true if the socket MAY take output still: its peer is not known to be
 * gone (closed or reset, not only done sending). A write to one which is
 * gone fails, and TLS reads nothing after it. */
static bool tls_peer_may_read(int socket) {

    struct pollfd pfd = {.fd = socket, .events = POLLOUT};

    if (1 != poll(&pfd, 1, 0))
        return true;

    return 0 == (pfd.revents & (POLLHUP | POLLERR | POLLNVAL));
}

/* The test replaces it (a peer which goes between the look and the write),
 * when it is built: nothing to replace in the library */
#ifndef TLS_PEER_MAY_READ
#define TLS_PEER_MAY_READ(socket) tls_peer_may_read(socket)
#endif

/*----------------------------------------------------------------------------*/

/* IO of each TLS connection: accepted ones, the HTTPS / websocket ones of
 * them, and the outgoing ones.
 *
 * conn is used until something is called which MAY close the connection
 * (a callback of the user, the handlers of HTTPS and websockets), and
 * looked up again afterwards. The lock of the connection is neither held
 * during these calls nor touched after the connection was closed. */
/* What tls_event does with the connection after one of its steps */
typedef enum TlsStep {

    TLS_STEP_ON,   // the next step
    TLS_STEP_DONE, // nothing else with this event, conn MAY be gone
    TLS_STEP_CLOSE // close the connection

} TlsStep;

/*----------------------------------------------------------------------------*/

/* A connection whose input is paused: sends the output, and goes on with the
 * input once all of it is sent. resumed is set if the requests held back are
 * to be processed, before anything else is read. */
static TlsStep tls_resume(ov_io *self, Connection *conn, uint8_t *events,
                          bool *resumed) {

    /* Neither the input nor its end is watched: the peer is gone, and
     * the output which waits for it can not be sent. */
    if (*events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
        return TLS_STEP_CLOSE;

    if (!tls_flush(self, conn))
        return TLS_STEP_CLOSE;

    // (TLS needs input to go on, see tls_flush)
    if (conn->io_data.in_paused) {

        if (out_pending(conn))
            return TLS_STEP_DONE;

        if (!input_resume(self, conn))
            return TLS_STEP_CLOSE;

        /* TLS MAY hold input the event loop does not see: read in any
         * case */
        *events = OV_EVENT_IO_IN;
        *resumed = true;
    }

    return TLS_STEP_ON;
}

/*----------------------------------------------------------------------------*/

static TlsStep tls_handshake_step(ov_io *self, Connection *conn,
                                  uint8_t *events) {

    if (!tls_handshake(self, conn))
        return TLS_STEP_CLOSE;

    if (!conn->tls.handshaked) {

        if (*events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
            return TLS_STEP_CLOSE;

        return TLS_STEP_DONE;
    }

    // done: the peer MAY have sent data behind its handshake
    *events |= OV_EVENT_IO_IN;

    return TLS_STEP_ON;
}

/*----------------------------------------------------------------------------*/

/* The input budget of the event is used up: the rest of the input is read
 * later, TLS_STEP_DONE. TLS_STEP_ON if it could not be deferred. */
static TlsStep tls_budget_spent(ov_io *self, Connection *conn, uint8_t events,
                                bool flush) {

    const int socket = conn->socket;

    /* The flush of the event (see flush_after_read) before the
     * rest is deferred: once skipped, each deferred read and
     * each event of the loop deferred again before it, and
     * the output waited until all of the input was read. Not
     * to a peer which is gone: the write failed, and the rest
     * of the input was lost (the connection is closed by the
     * flush after the last of it). One found by the write
     * only (it went after the look) is closed: TLS reads
     * nothing after the failed write, the rest of the input
     * is lost either way (it went on reading, which failed). */
    if ((flush || conn->io_data.out.buffer) &&
        TLS_PEER_MAY_READ(socket) && !tls_flush(self, conn))
        return TLS_STEP_CLOSE;

    if (defer_input(self, conn, events))
        return TLS_STEP_DONE;

    return TLS_STEP_ON;
}

/*----------------------------------------------------------------------------*/

/* tls_read failed */
static TlsStep tls_input_ended(ov_io *self, Connection *conn,
                               uint8_t events) {

    /* The peer closed TLS: it is done sending, but MAY read
     * still (a request, then its close notify). What waits
     * for it (the answer, the rest of a file) is sent, then
     * the connection is closed. Closed here, the peer got a
     * part of it only. An end of the input without the close
     * of TLS counts as one (SSL_OP_IGNORE_UNEXPECTED_EOF), any
     * other failure is a broken connection. */
    if ((events & OV_EVENT_IO_ERR) || !out_pending(conn) ||
        !conn->tls.ssl ||
        !(SSL_get_shutdown(conn->tls.ssl) & SSL_RECEIVED_SHUTDOWN))
        return TLS_STEP_CLOSE;

    conn->io_data.in_eof = true;
    close_after_flush(self, conn);

    /* (output pending: registered for it by close_after_flush,
     * closed once it is sent; closed by a deferred action if
     * that failed) */
    return TLS_STEP_DONE;
}

/*----------------------------------------------------------------------------*/

/* Hand input to whoever wants it. Returns false if the connection is gone. */
static bool tls_deliver(ov_io *self, Connection *conn, uint8_t *buffer,
                        size_t bytes) {

    const int socket = conn->socket;
    const uint64_t id = conn->id;

    switch (conn->type) {

    case OV_IO_WEB_CONNECTION:
    case OV_IO_WEBSOCKET_CONNECTION:

        process_https_io(self, socket, id, buffer, bytes);
        break;

    default:

        if (conn->config.callbacks.io)
            conn->config.callbacks.io(
                conn->config.callbacks.userdata, socket, conn->domain,
                (ov_memory_pointer){.start = buffer, .length = bytes});
        break;
    }

    // closed by what was called
    return NULL != connection_get(self, socket, id);
}

/*----------------------------------------------------------------------------*/

/* Read until TLS has nothing left. One SSL_read per event left the rest of a
 * record which did not fit into the buffer within TLS, where the event loop
 * does not see it: it was delivered with the next data of the peer only.
 *
 * The others first, the rest later: one event with a socket full of tiny
 * records called the callback for each of them, while all other connections
 * waited (see OV_IO_INPUT_BUDGET). */
static TlsStep tls_input(ov_io *self, Connection *conn, uint8_t events,
                         bool resumed, bool flush_after_read) {

    const int socket = conn->socket;
    const uint64_t id = conn->id;

    conn->tls.read_wants_write = false;

    size_t calls = 0;
    bool budget = true;

    if (resumed) {

        process_https_held(self, socket, id);
        calls++;

        // closed by what was called
        if (!connection_get(self, socket, id))
            return TLS_STEP_DONE;
    }

    while (!conn->closing) {

        /* Paused: the rest of the input is read once the output is
         * sent, its end (a close) is reported again then. An error is
         * none of the input: nothing can be sent any more. */
        if (conn->io_data.in_paused) {

            if (events & OV_EVENT_IO_ERR)
                return TLS_STEP_CLOSE;

            return TLS_STEP_DONE;
        }

        if (budget && (calls >= self->input_budget)) {

            budget = false;

            TlsStep step =
                tls_budget_spent(self, conn, events, flush_after_read);
            if (TLS_STEP_ON != step)
                return step;
        }

        uint8_t buffer[OV_SSL_MAX_BUFFER];
        size_t bytes = 0;

        int r = tls_read(conn, buffer, OV_SSL_MAX_BUFFER, &bytes);

        if (r < 0)
            return tls_input_ended(self, conn, events);

        if (0 == r)
            break;

        calls++;

        if (!tls_deliver(self, conn, buffer, bytes))
            return TLS_STEP_DONE;

        if (conn->closing || !conn->tls.ssl)
            break;

        if (conn->io_data.in_paused)
            continue;

        /* With a close all of the input is read, up to its end: the
         * peer is done sending, so what it sent is all there is, and
         * there MAY be no other event for it (a loop MAY report a
         * close once only). What the socket held behind the records
         * TLS had taken was lost with the close below. */
        if (!(events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR)) &&
            !SSL_has_pending(conn->tls.ssl))
            break;
    }

    return TLS_STEP_ON;
}

/*----------------------------------------------------------------------------*/

static bool tls_event_run(ov_io *self, int socket, uint8_t events) {

    Connection *conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn)
        goto error;

    TlsStep step = TLS_STEP_ON;

    if (conn->closing) {

        /* An event is no activity here: last_update_usec is the time of
         * the last output the socket took, see tls_flush. */

        if (conn->lingering) {

            if (linger_event(conn, events))
                return true;

            goto close;
        }

        if (conn->close_after_flush && out_pending(conn) &&
            tls_flush_before_close(self, conn, events))
            return true;

        if (conn->close_after_flush && !out_pending(conn) &&
            !(events & OV_EVENT_IO_ERR) && linger_start(self, conn))
            return true;

        goto close;
    }

    conn->last_update_usec = ov_time_get_current_time_usecs();

    bool resumed = false;

    if (conn->io_data.in_paused)
        step = tls_resume(self, conn, &events, &resumed);

    if (TLS_STEP_ON != step)
        goto stop;

    /* What the peer sent before it closed is read first, whatever the
     * loop reports with the close: one MAY report it without IN while
     * input is unread still, see io_stream. */

    if (events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
        events |= OV_EVENT_IO_IN;

    if (!conn->tls.handshaked)
        step = tls_handshake_step(self, conn, &events);

    if (TLS_STEP_ON != step)
        goto stop;

    /* A write which fails (the peer is gone) closes the connection, and
     * TLS reads nothing after it (OpenSSL: no I/O after a fatal error).
     * What the peer sent before it went is read first, as io_stream does,
     * where the event tells about it (input, a close, an error): flushed
     * first, the write failed and the input was lost (epoll reports the
     * end of a peer which did not read as OUT|IN|CLOSE). */
    const bool flush =
        (0 != (events & OV_EVENT_IO_OUT)) || conn->io_data.out_enabled;
    const bool flush_after_read = flush && (0 != (events & OV_EVENT_IO_IN));

    if (flush && !flush_after_read) {

        if (!tls_flush(self, conn))
            goto close;

        // a read which had to wait until TLS is able to write
        if ((events & OV_EVENT_IO_OUT) && conn->tls.read_wants_write)
            events |= OV_EVENT_IO_IN;
    }

    if (events & OV_EVENT_IO_IN) {

        step = tls_input(self, conn, events, resumed, flush_after_read);
        if (TLS_STEP_ON != step)
            goto stop;

        /* A write which had to wait for input of the peer (see tls_flush):
         * there is no writable event for it. And the flush of the event,
         * after its input. */

        if (!conn->closing &&
            (flush_after_read || conn->io_data.out.buffer) &&
            !tls_flush(self, conn))
            goto close;
    }

    /* The input above MAY have been answered with output to be sent
     * before the close, and its end is reported as a close by some loops:
     * a peer which is done sending, but reads, is not closed here. */
    /* This holds for an answer without a close too (keep-alive): there is
     * no next request, so the connection is closed once it is sent. */
    if ((events & OV_EVENT_IO_CLOSE) && (events & OV_EVENT_IO_IN) &&
        !(events & OV_EVENT_IO_ERR) && !conn->closing && out_pending(conn))
        close_after_flush(self, conn);

    if ((events & OV_EVENT_IO_CLOSE) && conn->closing &&
        conn->close_after_flush && out_pending(conn) &&
        tls_flush_before_close(self, conn, events))
        return true;

    if (conn->lingering && !(events & OV_EVENT_IO_ERR))
        return true;

    if (events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
        goto close;

    return true;

stop:
    if (TLS_STEP_DONE == step)
        return true;
close:
    ov_dict_del(self->connections, (void *)(intptr_t)socket);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool tls_event(int socket, uint8_t events, void *data) {

    ov_io *self = ov_io_cast(data);
    if (!self)
        return false;

    // a callback MAY free the io: done once nothing uses it any more
    io_enter_scope(self);
    bool ok = tls_event_run(self, socket, events);
    io_leave_scope(self);
    return ok;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_stream_ssl(int socket, uint8_t events, void *data) {

    return tls_event(socket, events, data);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_stream_https(int socket, uint8_t events, void *data) {

    return tls_event(socket, events, data);
}

/*----------------------------------------------------------------------------*/

static bool accept_tls_base(
    int socket, uint8_t events, void *data, ConnectionType type,
    bool (*callback)(int socket, uint8_t events, void *userdata)) {

    SSL *ssl = NULL;
    Connection *conn = NULL;

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *listener_conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!listener_conn)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {
        close_listener(self, socket);
        goto done;
    }

    if (!(events & OV_EVENT_IO_IN))
        goto error;

    uint64_t listener_id = listener_conn->id;

    conn = accept_stream_base(self, listener_conn, socket, callback);
    if (!conn)
        goto error;

    listener_conn = connection_get(self, socket, listener_id);

    conn->type = type;

    if (listener_conn && listener_conn->tls.ctx) {

        ssl = SSL_new(listener_conn->tls.ctx);

    } else if (0 != self->domain.size) {

        size_t id = 0;
        if (-1 != self->domain.default_domain)
            id = (size_t)self->domain.default_domain;

        ssl = SSL_new(self->domain.array[id].context.tls);
    }

    if (!ssl)
        goto unroll;

    if (1 != SSL_set_fd(ssl, conn->socket))
        goto unroll;

    SSL_set_accept_state(ssl);

    if (OV_IO_WEB_CONNECTION == type)
        SSL_set_mode(ssl, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    conn->tls.handshaked = false;
    conn->tls.ssl = ssl;

done:
    return true;

unroll:

    /* The new connection, not the listener: socket was closed here, which
     * is the listener. */
    ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);

error:
    if (ssl)
        SSL_free(ssl);
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool accept_tls(int socket, uint8_t events, void *data) {

    return accept_tls_base(socket, events, data, OV_IO_CONNECTION,
                           io_stream_ssl);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool accept_https(int socket, uint8_t events, void *data) {

    return accept_tls_base(socket, events, data, OV_IO_WEB_CONNECTION,
                           io_stream_https);
}

/*----------------------------------------------------------------------------*/

static bool load_certificate(SSL_CTX *ctx, ov_io_ssl_config *config) {

    if (!ctx || !config)
        goto error;

    ERR_clear_error();

    if (!check_regular_readable_file(config->certificate.cert, false)) {
        ov_log_error("%s certificate %s is not a readable regular file",
                     config->domain, config->certificate.cert);
        goto error;
    }

    if (!check_regular_readable_file(config->certificate.key, true)) {
        ov_log_error("%s private key %s is not a readable regular file",
                     config->domain, config->certificate.key);
        goto error;
    }

    if (SSL_CTX_use_certificate_chain_file(ctx, config->certificate.cert) !=
        1) {
        char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
        ERR_error_string_n(ERR_get_error(), errorstring,
                           OV_SSL_ERROR_STRING_BUFFER_SIZE);
        ov_log_error("%s failed to load certificate "
                     "from %s | %s",
                     config->domain, config->certificate.cert, errorstring);
        goto error;
    }

    if (SSL_CTX_use_PrivateKey_file(ctx, config->certificate.key,
                                    SSL_FILETYPE_PEM) != 1) {
        char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
        ERR_error_string_n(ERR_get_error(), errorstring,
                           OV_SSL_ERROR_STRING_BUFFER_SIZE);
        ov_log_error("%s failed to load key "
                     "from %s | %s",
                     config->domain, config->certificate.key, errorstring);
        goto error;
    }

    if (SSL_CTX_check_private_key(ctx) != 1) {
        ov_log_error("%s failure private key for\n"
                     "CERT | %s\n"
                     " KEY | %s",
                     config->domain, config->certificate.cert,
                     config->certificate.key);
        goto error;
    }

    ov_log_debug("loaded SSL certificate \n file %s\n key %s\n",
                 config->certificate.cert, config->certificate.key);

    ERR_clear_error();
    return true;
error:
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

static bool load_verify_locations(SSL_CTX *ctx, ov_io_ssl_config *config) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE];
    unsigned long errorcode = 0;
    int r = 0;

    if (!ctx || !config)
        goto error;

    ERR_clear_error();

    if (0 == config->verify_depth)
        config->verify_depth = 4;

    const char *file = NULL;
    const char *path = NULL;
    const char *client_ca = NULL;

    if (0 != config->ca.file[0])
        file = config->ca.file;
    if (0 != config->ca.path[0])
        path = config->ca.path;
    if (0 != config->ca.client_ca[0])
        client_ca = config->ca.client_ca;

    if (config->no_client_cert) {

        if (client_ca) {
            ov_log_error(
                "SSL no_client_cert cannot be combined with client_ca");
            goto error;
        }

        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
        SSL_CTX_set_mode(ctx, SSL_MODE_AUTO_RETRY);
        ERR_clear_error();
        return true;
    }

    if (file || path) {

        if (file && !check_regular_readable_file(file, false)) {
            ov_log_error("CA file %s is not a readable regular file", file);
            goto error;
        }

        if (path && !check_readable_dir(path)) {
            ov_log_error("CA path %s is not a readable directory", path);
            goto error;
        }

        ERR_clear_error();
        r = SSL_CTX_load_verify_locations(ctx, file, path);

        if (r != 1) {

            errorcode = ERR_get_error();

            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);

            ov_log_error("SSL_CTX_load_verify_locations failed | %s",
                         errorstring);

            goto error;
        }

        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        SSL_CTX_set_verify_depth(ctx, config->verify_depth);

    } else if (!client_ca) {

        ov_log_error(
            "SSL without verify - cannot verify any incoming certs - abort");

        goto error;
    }

    if (client_ca) {

        if (!check_regular_readable_file(client_ca, false)) {
            ov_log_error("client CA file %s is not a readable regular file",
                         client_ca);
            goto error;
        }

        ERR_clear_error();

        /* A client CA is configured: a client MUST present a certificate
         * of it. client_ca was never read from the config, so a client
         * without any certificate was accepted. */

        STACK_OF(X509_NAME) *names = SSL_load_client_CA_file(client_ca);

        if (!names) {

            ov_log_error("failed to load client CA from %s", client_ca);
            goto error;
        }

        // names are owned by ctx from here on
        SSL_CTX_set_client_CA_list(ctx, names);

        /* The CA the clients are asked for is the only one they are verified
         * with: a store of its own, a client with a certificate of ca.file or
         * ca.path (which are there for the chain of our own one) was accepted */
        X509_STORE *store = X509_STORE_new();
        bool ok = store &&
                  (1 == X509_STORE_load_locations(store, client_ca, NULL)) &&
                  (1 == SSL_CTX_set1_verify_cert_store(ctx, store));
        X509_STORE_free(store);

        if (!ok) {

            ov_log_error("failed to load client CA from %s", client_ca);
            goto error;
        }

        SSL_CTX_set_verify(
            ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);

        SSL_CTX_set_verify_depth(ctx, config->verify_depth);

        /* Disable session tickets for mTLS so static unrotated ticket keys
         * cannot bypass fresh client certificate verification or PFS. */
        SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET);
#if OPENSSL_VERSION_NUMBER >= 0x10101000L
        SSL_CTX_set_num_tickets(ctx, 0);
#endif
    }

    SSL_CTX_set_mode(ctx, SSL_MODE_AUTO_RETRY);

    ERR_clear_error();
    return true;
error:
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

/* The domain of a listener with a certificate of its own is kept with its
 * SSL_CTX, which lives as long as one SSL of an accepted connection: the
 * client hello callback got the Connection of the listener, which MAY be
 * closed before the client of an accepted connection sent its hello. */

static int g_ctx_domain_index = -1;

/*----------------------------------------------------------------------------*/

static void ctx_domain_free(void *parent, void *ptr, CRYPTO_EX_DATA *ad,
                            int idx, long argl, void *argp) {

    UNUSED(parent);
    UNUSED(ad);
    UNUSED(idx);
    UNUSED(argl);
    UNUSED(argp);

    free(ptr);
    return;
}

/*----------------------------------------------------------------------------*/

static int tls_client_hello_callback_no_sni(SSL *ssl, int *al, void *arg) {

    UNUSED(arg);

    const unsigned char *str = NULL;
    size_t str_len = 0;

    if (0 == SSL_client_hello_get0_ext(ssl, TLSEXT_TYPE_server_name, &str,
                                       &str_len)) {

        /* In case the header extension for host name is NOT set,
         * the default certificate of the configured will be used.*/

    } else {

        /* check SNI */

        const uint8_t *hostname = NULL;
        size_t hostname_length = 0;

        if (!parse_sni_extension(str, str_len, &hostname, &hostname_length))
            goto error;

        const char *domain = NULL;

        SSL_CTX *ctx = SSL_get_SSL_CTX(ssl);

        if (ctx && (-1 != g_ctx_domain_index))
            domain = SSL_CTX_get_ex_data(ctx, g_ctx_domain_index);

        if (!domain)
            goto error;

        /* the name, not a name the domain starts with */

        if (strlen(domain) != hostname_length)
            goto error;

        if (0 != strncasecmp((const char *)hostname, domain, hostname_length))
            goto error;
    }

    return SSL_CLIENT_HELLO_SUCCESS;

error:
    if (al)
        *al = SSL_AD_UNRECOGNIZED_NAME;
    return SSL_CLIENT_HELLO_ERROR;
}

/*----------------------------------------------------------------------------*/

static pthread_once_t g_ctx_domain_index_once = PTHREAD_ONCE_INIT;

static void init_ctx_domain_index(void) {

    g_ctx_domain_index =
        SSL_CTX_get_ex_new_index(0, NULL, NULL, NULL, ctx_domain_free);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool open_listener_ctx(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    SSL_CTX *ctx = NULL;
    char *domain = NULL;

    if (TLS != conn->config.socket.type)
        return true;

    if (0 == conn->config.ssl.certificate.cert[0]) {

        const ov_io_ssl_config *ssl = &conn->config.ssl;

        if ((0 != ssl->certificate.key[0]) || (0 != ssl->ca.client_ca[0]) ||
            (0 != ssl->ca.file[0]) || (0 != ssl->ca.path[0]) ||
            ssl->no_client_cert || (0 != ssl->verify_depth) ||
            ssl->allow_tls12 || (OV_PQC_POLICY_HYBRID != ssl->pqc)) {

            ov_log_error(
                "SNI-based TLS listener without a dedicated certificate "
                "cannot configure per-listener TLS/CA/mTLS/PQC options");
            return false;
        }

        return true;
    }

    // dedicated ctx required

    ERR_clear_error();

    pthread_once(&g_ctx_domain_index_once, init_ctx_domain_index);

    if (-1 == g_ctx_domain_index)
        goto error;

    ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx)
        goto error;

    // see ov_domain.c: the end of the input without a close notify
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
    SSL_CTX_set_options(ctx, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif

    // Fails if the OpenSSL in use lacks TLS 1.3: never fall back silently
    if ((1 != SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION)) ||
        (1 != SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION)))
        goto error;

    if (!ov_pqc_configure_tls_ctx_with_policy(ctx, conn->config.ssl.pqc))
        goto error;

    if (!load_certificate(ctx, &conn->config.ssl))
        goto error;
    if (!load_verify_locations(ctx, &conn->config.ssl))
        goto error;

    /* Required to resume a session of a client which was verified: it failed
     * with each connection but the first one. (The tickets are encrypted with
     * a key of this ctx, no other listener accepts them.) */
    if (1 != SSL_CTX_set_session_id_context(
                 ctx, (const unsigned char *)"ov_io listener", 14))
        goto error;

    /* Without domain no name a client asks for is accepted: the name is
     * what the host and the origin of a request are checked against, so it
     * is never the one the client claims. */
    if (0 == conn->config.ssl.domain[0])
        ov_log_warning("TLS listener at socket %i has a certificate but no "
                       "ssl.domain: clients which ask for a server name "
                       "(SNI) are rejected",
                       conn->socket);

    domain = ov_string_dup(conn->config.ssl.domain);
    if (!domain)
        domain = calloc(1, 1);

    if (!domain || (1 != SSL_CTX_set_ex_data(ctx, g_ctx_domain_index, domain)))
        goto error;

    // freed with ctx
    domain = NULL;

    SSL_CTX_set_client_hello_cb(ctx, tls_client_hello_callback_no_sni, NULL);

    conn->tls.ctx = ctx;
    ERR_clear_error();
    return true;
error:
    domain = ov_data_pointer_free(domain);
    if (ctx)
        SSL_CTX_free(ctx);
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_update_certificate(ov_io *self, int socket,
                              const ov_io_ssl_config *ssl) {

    if (!ov_io_cast(self) || !ssl || (0 == ssl->certificate.cert[0]))
        return false;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!conn || (OV_IO_LISTENER != conn->type) || !conn->tls.ctx)
        return false;

    // (large: paths)
    ov_io_ssl_config *former = calloc(1, sizeof(ov_io_ssl_config));
    if (!former)
        return false;

    SSL_CTX *former_ctx = conn->tls.ctx;

    *former = conn->config.ssl;
    conn->config.ssl = *ssl;

    const bool ok = open_listener_ctx(self, conn);

    if (ok) {
        // each connection which was accepted holds a reference
        SSL_CTX_free(former_ctx);
    } else {
        conn->config.ssl = *former;
    }

    free(former);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool perform_client_handshake_triggered(uint32_t timer_id, void *data) {

    Connection *conn = (Connection *)data;

    OV_ASSERT(timer_id == conn->timer_id);
    conn->timer_id = OV_TIMER_INVALID;

    ov_io *self = conn->io;
    int sock = conn->socket;
    uint64_t id = conn->id;

    io_enter_scope(self);

    if (conn->closing || !tls_handshake(self, conn)) {
        ov_dict_del(self->connections, (void *)(intptr_t)sock);
        goto done;
    }

    conn = connection_get(self, sock, id);
    if (conn && conn->tls.handshaked && conn->tls.ssl &&
        SSL_has_pending(conn->tls.ssl)) {
        tls_event(sock, OV_EVENT_IO_IN, self);
    }

done:
    io_leave_scope(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* One step of the handshake of an outgoing connection, with conn->lock
 * held. The connection is NOT closed here. */
OV_IO_INTERNAL HandshakeState tls_perform_client_handshake(Connection *conn,
                                                   bool *want_write) {

    int n = 0, r = 0;

    OV_ASSERT(conn);
    OV_ASSERT(want_write);

    if (!conn || !conn->tls.ssl || (-1 == conn->socket))
        goto error;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    ov_io *base = conn->io;
    ov_event_loop *loop = base->config.loop;

    /* Switch of the timer */

    if (conn->timer_id != OV_TIMER_INVALID) {

        loop->timer.unset(loop, conn->timer_id, NULL);
        conn->timer_id = OV_TIMER_INVALID;
    }

    ERR_clear_error();
    errno = 0;

    r = tls_ssl_connect(conn->tls.ssl);

    if (1 == r) {

        /* The chain of the certificate of the peer is verified with the
         * configured CA (SSL_VERIFY_PEER, see init_ssl_client).
         *
         * The name of the peer is verified as well, see
         * tls_client_verify_peer_name. */

        if (SSL_get_verify_result(conn->tls.ssl) != X509_V_OK)
            goto error;

        if (SSL_VERIFY_PEER & SSL_get_verify_mode(conn->tls.ssl)) {
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
            X509 *peer = SSL_get1_peer_certificate(conn->tls.ssl);
#else
            X509 *peer = SSL_get_peer_certificate(conn->tls.ssl);
#endif
            if (!peer)
                goto error;
            X509_free(peer);
        }

        conn->tls.handshaked = true;
        return OV_IO_HANDSHAKE_DONE;
    }

    n = SSL_get_error(conn->tls.ssl, r);

    switch (n) {

    case SSL_ERROR_WANT_WRITE:
        *want_write = true;
        break;

    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_CONNECT:
    case SSL_ERROR_WANT_ACCEPT:
    case SSL_ERROR_WANT_X509_LOOKUP:
    case SSL_ERROR_WANT_ASYNC:
    case SSL_ERROR_WANT_ASYNC_JOB:
    case SSL_ERROR_WANT_CLIENT_HELLO_CB:
        /* try again */
        break;

    case SSL_ERROR_SYSCALL:

        if ((r < 0) && ((EAGAIN == errno) || (EINTR == errno)))
            break;

        /* nonrecoverable IO error */
        goto error;

    case SSL_ERROR_SSL:

        /* nonrecoverable SSL error */
        log_ssl_error("client handshake", conn->socket);

        SSL_free(conn->tls.ssl);
        conn->tls.ssl = NULL;
        goto error;

    default:
        // SSL_ERROR_ZERO_RETURN: close
        goto error;
    }

    /*
     *      Handshake not successfull, but also not failed yet.
     *      It goes on with the next event of the socket, and in addition
     *      with a timed callback.
     */

    conn->timer_id =
        loop->timer.set(loop, 50000, conn, perform_client_handshake_triggered);

    if (OV_TIMER_INVALID == conn->timer_id) {
        ov_log_error("Failed to reenable trigger "
                     "for SSL client handshake");
        goto error;
    }

    return OV_IO_HANDSHAKE_AGAIN;

error:
    return OV_IO_HANDSHAKE_FAILED;
}

/*----------------------------------------------------------------------------*/

/* Tell openssl which name the certificate of the peer has to be for:
 * ssl.domain if set, the host of the socket otherwise. The host of a
 * socket may be an IP address, which is to be within the certificate as
 * IP address then.
 *
 * Checked by openssl within the handshake (SSL_VERIFY_PEER). */
static bool tls_client_verify_peer_name(Connection *conn) {

    OV_ASSERT(conn);
    OV_ASSERT(conn->tls.ssl);

    const char *name = conn->config.ssl.domain;

    if (0 == name[0])
        name = conn->config.socket.host;

    if (0 == name[0]) {

        ov_log_error("SSL client %i without domain and host "
                     "- cannot verify the name of the peer - abort",
                     conn->socket);
        return false;
    }

    X509_VERIFY_PARAM *param = SSL_get0_param(conn->tls.ssl);
    if (!param)
        return false;

    unsigned char address[sizeof(struct in6_addr)] = {0};

    if ((1 == inet_pton(AF_INET, name, address)) ||
        (1 == inet_pton(AF_INET6, name, address))) {

        if (1 != X509_VERIFY_PARAM_set1_ip_asc(param, name))
            return false;

    } else {

        // no partial wildcards (f*.example.com)
        X509_VERIFY_PARAM_set_hostflags(param,
                                        X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);

        if (1 != X509_VERIFY_PARAM_set1_host(param, name, 0))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool init_ssl_client(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
    unsigned long errorcode = 0;

    int r = 0;

    ERR_clear_error();

    conn->tls.ctx = SSL_CTX_new(TLS_client_method());
    if (!conn->tls.ctx)
        goto error;

    // see ov_domain.c: the end of the input without a close notify
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
    SSL_CTX_set_options(conn->tls.ctx, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif

    int min_proto =
        conn->config.ssl.allow_tls12 ? TLS1_2_VERSION : TLS1_3_VERSION;
    if (1 != SSL_CTX_set_min_proto_version(conn->tls.ctx, min_proto))
        goto error;

    if (!ov_pqc_configure_tls_ctx_with_policy(conn->tls.ctx,
                                              conn->config.ssl.pqc))
        goto error;

    if (conn->config.ssl.verify_depth == 0)
        conn->config.ssl.verify_depth = 4;

    const char *file = NULL;
    const char *path = NULL;

    if (0 != conn->config.ssl.ca.file[0])
        file = conn->config.ssl.ca.file;
    if (0 != conn->config.ssl.ca.path[0])
        path = conn->config.ssl.ca.path;

    if (file || path) {

        if (file && !check_regular_readable_file(file, false)) {
            ov_log_error("SSL client %i CA file %s is not a readable regular "
                         "file",
                         conn->socket, file);
            goto error;
        }

        if (path && !check_readable_dir(path)) {
            ov_log_error("SSL client %i CA path %s is not a readable directory",
                         conn->socket, path);
            goto error;
        }

        ERR_clear_error();
        r = SSL_CTX_load_verify_locations(conn->tls.ctx, file, path);

        if (r != 1) {

            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);
            ov_log_error("SSL_CTX_load_verify_locations failed "
                         "at socket %i | %s",
                         conn->socket, errorstring);
            goto error;
        }

    } else {

        ov_log_error("SSL client %i without verify "
                     "- cannot verify any incoming certs - abort",
                     conn->socket);

        goto error;
    }

    if (0 != conn->config.ssl.certificate.cert[0]) {

        if (!check_regular_readable_file(conn->config.ssl.certificate.cert,
                                         false))
            goto error;

        if (!check_regular_readable_file(conn->config.ssl.certificate.key,
                                         true))
            goto error;

        if (1 != SSL_CTX_use_certificate_chain_file(
                     conn->tls.ctx, conn->config.ssl.certificate.cert))
            goto error;

        if (1 != SSL_CTX_use_PrivateKey_file(conn->tls.ctx,
                                             conn->config.ssl.certificate.key,
                                             SSL_FILETYPE_PEM))
            goto error;

        if (1 != SSL_CTX_check_private_key(conn->tls.ctx))
            goto error;
    }

    SSL_CTX_set_mode(conn->tls.ctx, SSL_MODE_AUTO_RETRY);
    SSL_CTX_set_verify(conn->tls.ctx, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_verify_depth(conn->tls.ctx, conn->config.ssl.verify_depth);

    /* init ssl */

    conn->tls.ssl = SSL_new(conn->tls.ctx);
    if (!conn->tls.ssl)
        goto error;
    conn->io_data.callback = io_stream_ssl;

    /* create read bio */

    if (1 != SSL_set_fd(conn->tls.ssl, conn->socket)) {
        ov_log_error("SSL_set_fd failed at socket %i", conn->socket);
        goto error;
    }

    SSL_set_connect_state(conn->tls.ssl);

    if (0 != conn->config.ssl.domain[0]) {

        /* RFC 6066 Section 3: literal IPv4 and IPv6 addresses are not
         * permitted in HostName SNI. */
        unsigned char address[sizeof(struct in6_addr)] = {0};
        const bool is_ip =
            (1 == inet_pton(AF_INET, conn->config.ssl.domain, address)) ||
            (1 == inet_pton(AF_INET6, conn->config.ssl.domain, address));

        if (!is_ip &&
            (1 != SSL_set_tlsext_host_name(conn->tls.ssl,
                                           (char *)conn->config.ssl.domain))) {
            goto error;
        }

        ov_string_copy(conn->domain, conn->config.ssl.domain, PATH_MAX);
    }

    /* The certificate of the peer MUST be one for the peer we connect to:
     * a certificate of the CA for any other name was accepted. */

    if (!tls_client_verify_peer_name(conn))
        goto error;

    /* A handshake which fails at once is a failure of this function: its
     * result was ignored, and the caller went on with the connection the
     * handshake had freed. */

    ERR_clear_error();

    if (!tls_handshake(self, conn))
        goto error;

    return true;
error:
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

/* Make a connected socket a connection of the io. To be called by the
 * thread of the event loop.
 *
 * @param defer_connected   call the connected callback once the caller
 *                          returned to the event loop, instead of now
 *
 * @returns the socket, -1 on error. The socket is closed on error, and
 * queued for a reconnect if config.auto_reconnect is set. */

/*
 *      ------------------------------------------------------------------------
 *
 *      DOMAIN FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

bool ov_io_enable_domain(ov_io *self,
    const char *name,
    const char *cert,
    const char *key,
    const char *path,
    const char *ca_file,
    const char *ca_path){

    ov_domain *array = NULL;

    if (!ov_io_cast(self) || !name || !cert || !key) goto error;

    if ((0 == name[0]) || (strlen(name) >= PATH_MAX) ||
        (strlen(cert) >= PATH_MAX) || (strlen(key) >= PATH_MAX) ||
        (path && (strlen(path) >= PATH_MAX)) ||
        (ca_file && (strlen(ca_file) >= PATH_MAX)) ||
        (ca_path && (strlen(ca_path) >= PATH_MAX)))
        goto error;

    if (ov_io_get_domain(self, name)) {
        ov_log_error("domain |%s| already enabled", name);
        goto error;
    }

    ov_domain_config config = (ov_domain_config){0};
    strncpy((char*)config.name.start, name, PATH_MAX - 1);
    config.name.length = strlen(name);

    strncpy(config.certificate.cert, cert, PATH_MAX - 1);
    strncpy(config.certificate.key, key, PATH_MAX - 1);

    if (path)
        strncpy(config.path, path, PATH_MAX - 1);

    if (ca_file)
        strncpy(config.certificate.ca.file, ca_file, PATH_MAX - 1);

    if (ca_path)
        strncpy(config.certificate.ca.path, ca_path, PATH_MAX - 1);

    if (!ov_domain_config_verify(&config))
        goto error;

    /* A new array with one more domain. The domains which exist are moved
     * as they are, with their TLS context and their callbacks: the first
     * bytes of each were copied only, their contexts freed, and the new
     * domain written behind the end of the new array. */

    const size_t size = self->domain.size;

    array = calloc(size + 1, sizeof(ov_domain));
    if (!array)
        goto error;

    if (0 != size)
        memcpy(array, self->domain.array, size * sizeof(ov_domain));

    ov_domain *domain = &array[size];

    if (!ov_domain_init(domain))
        goto error;

    domain->config = config;

    if (!ov_domain_init_tls_context(domain))
        goto error;

    if (!tls_init_context(self, domain)) {
        ov_domain_deinit_tls_context(domain);
        goto error;
    }

    // the memory only, what it points to belongs to the new array
    self->domain.array = ov_data_pointer_free(self->domain.array);

    self->domain.array = array;
    self->domain.size = size + 1;

    return true;

error:
    array = ov_data_pointer_free(array);
    return false;
}
