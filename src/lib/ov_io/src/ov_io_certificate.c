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
        @file           ov_io_certificate.c

        @brief          What ov_domain.c and ov_io_tls.c share to load a
                        certificate with its key, and to tell why it failed.

        ------------------------------------------------------------------------
*/
#include "ov_io_internal.h"

#include <ov_encryption/ov_dtls.h>

#include <unistd.h>

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL const char *io_tls_reason(int err, char *out, size_t size) {

    if (!out || (0 == size))
        return "";

    unsigned long code = ERR_peek_error();
    ERR_clear_error();

    if (0 != code) {
        ERR_error_string_n(code, out, size);
        return out;
    }

    if (0 == err)
        return "unknown reason";

    return ov_arch_strerror(err, out, size);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_check_regular_readable_file(const char *path,
                                                   bool is_private_key) {

    if (!path || (0 == path[0])) {
        errno = ENOENT;
        return false;
    }

    /* A key: the check of ov_dtls (regular file, at most 0640), which
     * ov_dtls_ctx_use_private_key_file repeats on the descriptor it reads */
    if (is_private_key) {
        int fd = ov_dtls_private_key_open(path);
        if (fd < 0)
            return false;
        close(fd);
        return true;
    }

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    int err = (0 == fstat(fd, &st)) ? 0 : errno;
    close(fd);

    if (0 != err) {
        errno = err;
        return false;
    }

    if (!S_ISREG(st.st_mode)) {
        ov_log_error("Path %s is not a regular file", path);
        errno = S_ISDIR(st.st_mode) ? EISDIR : EINVAL;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_check_readable_dir(const char *path) {

    if (!path || (0 == path[0])) {
        errno = ENOENT;
        return false;
    }

    struct stat st = {0};
    if (0 != stat(path, &st))
        return false;

    if (!S_ISDIR(st.st_mode)) {
        ov_log_error("Path %s is not a directory", path);
        errno = ENOTDIR;
        return false;
    }

    return 0 == access(path, R_OK | X_OK);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_load_certificate(SSL_CTX *ctx, const char *name,
                                        const char *cert, const char *key) {

    char reason[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};

    if (!ctx || !cert || !key)
        goto error;

    if (!name)
        name = "";

    // what is queued by something else is not the reason of a failure here
    ERR_clear_error();

    if (!io_check_regular_readable_file(cert, false)) {
        ov_log_error("%s certificate %s is not a readable regular file | %s",
                     name, cert, io_tls_reason(errno, reason, sizeof(reason)));
        goto error;
    }

    if (!io_check_regular_readable_file(key, true)) {
        ov_log_error("%s private key %s is not a readable regular file, or "
                     "refused | %s",
                     name, key, io_tls_reason(errno, reason, sizeof(reason)));
        goto error;
    }

    errno = 0;
    if (1 != SSL_CTX_use_certificate_chain_file(ctx, cert)) {
        ov_log_error("%s failed to load certificate from %s | %s", name, cert,
                     io_tls_reason(errno, reason, sizeof(reason)));
        goto error;
    }

    /* read from the descriptor checked (not by its path again). A key
     * refused by its mode or owner queues no error of OpenSSL: errno tells
     * why then */
    ERR_clear_error();
    if (!ov_dtls_ctx_use_private_key_file(ctx, key)) {
        ov_log_error("%s failed to load key from %s | %s", name, key,
                     io_tls_reason(errno, reason, sizeof(reason)));
        goto error;
    }

    if (1 != SSL_CTX_check_private_key(ctx)) {
        ov_log_error("%s failure private key for\n"
                     "CERT | %s\n"
                     " KEY | %s\n"
                     " %s",
                     name, cert, key, io_tls_reason(0, reason, sizeof(reason)));
        goto error;
    }

    ov_log_debug("%s loaded SSL certificate \n file %s\n key %s\n", name, cert,
                 key);

    ERR_clear_error();
    return true;
error:
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

static bool certificate_of_connection(const void *key, void *val, void *data) {

    UNUSED(key); // the fd, 0 is one
    UNUSED(data);

    const Connection *conn = val;

    // an accepted connection has the certificate of its listener
    if (conn && conn->tls.ctx && (0 != conn->config.ssl.certificate.cert[0]) &&
        ((OV_IO_LISTENER == conn->type) ||
         (OV_IO_CLIENT_CONNECTION == conn->type)))
        ov_dtls_ctx_log_expiry(conn->tls.ctx, conn->config.ssl.certificate.cert);

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void io_certificates_check(ov_io *self) {

    if (!self)
        return;

    const uint64_t day = 24ULL * 3600 * 1000 * 1000;
    const uint64_t now = ov_time_get_current_time_usecs();

    // (at the start each is logged when it is loaded)
    if (0 == self->certificates.all_usec)
        self->certificates.all_usec = now;

    if ((now >= self->certificates.all_usec) &&
        (now - self->certificates.all_usec < day))
        return;

    self->certificates.all_usec = now;

    for (size_t i = 0; i < self->domain.size; i++)
        ov_dtls_ctx_log_expiry(self->domain.array[i].context.tls,
                               self->domain.array[i].config.certificate.cert);

    ov_dict_for_each(self->connections, NULL, certificate_of_connection);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void io_client_certificate_log(ov_io *self, SSL_CTX *ctx,
                                              const char *cert) {

    if (!self || !cert)
        return;

    /* A client reads its certificate with each connection. Each certificate is
     * logged once a day, also if clients with others connect in between. */

    uint64_t path = 14695981039346656037ULL; // FNV-1a

    for (const char *c = cert; *c; c++)
        path = (path ^ (uint8_t)*c) * 1099511628211ULL;

    // the one of the path, else a free one or the one logged first
    size_t entry = 0;
    uint64_t usec = 0;

    for (size_t i = 0; i < OV_IO_CLIENT_CERTIFICATES; i++) {

        if ((0 != self->certificates.client[i].usec) &&
            (path == self->certificates.client[i].path)) {
            entry = i;
            usec = self->certificates.client[i].usec;
            break;
        }

        if (self->certificates.client[i].usec <
            self->certificates.client[entry].usec)
            entry = i;
    }

    if (!ov_dtls_ctx_log_expiry_daily(ctx, cert, &usec))
        return;

    self->certificates.client[entry].path = path;
    self->certificates.client[entry].usec = usec;
}
