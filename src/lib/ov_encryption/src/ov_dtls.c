/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_dtls.c
        @author         Markus

        @date           2023-12-13


        ------------------------------------------------------------------------
*/
#include "../include/ov_dtls.h"

#define OV_DTLS_KEYS_QUANTITY_DEFAULT 10
#define OV_DTLS_KEYS_LENGTH_DEFAULT 20
#define OV_DTLS_KEYS_LIFETIME_DEFAULT 300000000

/* Limits of what a config may ask for */
#define OV_DTLS_KEYS_QUANTITY_MAX 1000
#define OV_DTLS_KEYS_LENGTH_MIN 16
#define OV_DTLS_KEYS_LENGTH_MAX DTLS1_COOKIE_LENGTH
#define OV_DTLS_KEYS_LIFETIME_MIN 1000000 // 1s
#define OV_DTLS_RECONNECT_DEFAULT 50000   // 50ms

#define OV_DTLS_SSL_ERROR_STRING_BUFFER_SIZE 200

/*----------------------------------------------------------------------------*/

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_net/ov_config.h>
#include <ov_net/ov_socket.h>

#include "../include/ov_dtls_cookie.h"
#include "../include/ov_pqc.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>

/*----------------------------------------------------------------------------*/

struct ov_dtls {

    ov_dtls_config config;

    struct {

        SSL_CTX *ctx;
        uint64_t expiry_logged_usec; // ov_dtls_ctx_log_expiry_daily

        struct {

            uint32_t key_renew;

        } timer;

        /* Per-instance thread-safe DTLS cookie store (RFC 6347 §4.2.1). */
        ov_dtls_cookie_store *cookies;

    } dtls;

    char fingerprint[OV_DTLS_FINGERPRINT_MAX];
};

/*----------------------------------------------------------------------------*/

static void log_openssl_error(const char *what, const char *path) {

    char string[OV_DTLS_SSL_ERROR_STRING_BUFFER_SIZE] = {0};

    unsigned long code = ERR_get_error();

    if (0 == code) {
        snprintf(string, sizeof(string), "no openssl error");
    } else {
        ERR_error_string_n(code, string, sizeof(string));
    }

    // whatever else is queued belongs to this failure too
    ERR_clear_error();

    ov_log_error("DTLS %s %s | %s", what, path ? path : "", string);
}

/*----------------------------------------------------------------------------*/

/* New current keys, the current ones become the previous ones.
 * If there are no new keys, the keys stay as they are. */
static bool renew_cookie_keys(ov_dtls *self) {

    if (!self || !self->dtls.cookies)
        return false;

    return ov_dtls_cookie_store_initialize(self->dtls.cookies,
                                           self->config.dtls.keys.quantity,
                                           self->config.dtls.keys.length);
}

/*----------------------------------------------------------------------------*/

static bool renew_dtls_keys(uint32_t id, void *data);

/* A renew timer which could not be set is tried again after this */
#define OV_DTLS_KEYS_RENEW_RETRY_USEC OV_DTLS_KEYS_LIFETIME_MIN

static bool rearm_renew_timer(uint32_t id, void *data);

/* Sets the timer to renew the keys after their lifetime. If the loop does
 * not set it, a timer which tries it again soon (rearm_renew_timer), else
 * the keys were never rotated again. If neither is set, the next
 * ov_dtls_get_ctx() tries it again. */
static bool arm_renew_timer(ov_dtls *ssl) {

    ssl->dtls.timer.key_renew = OV_TIMER_INVALID;

    if (!ssl->config.loop || !ssl->config.loop->timer.set)
        return false;

    ssl->dtls.timer.key_renew = ssl->config.loop->timer.set(
        ssl->config.loop, ssl->config.dtls.keys.lifetime_usec, ssl,
        renew_dtls_keys);

    if (OV_TIMER_INVALID != ssl->dtls.timer.key_renew)
        return true;

    ov_log_error("Failed to set the DTLS key renew timer, tried again in "
                 "%" PRIu64 " usec",
                 (uint64_t)OV_DTLS_KEYS_RENEW_RETRY_USEC);

    ssl->dtls.timer.key_renew = ssl->config.loop->timer.set(
        ssl->config.loop, OV_DTLS_KEYS_RENEW_RETRY_USEC, ssl,
        rearm_renew_timer);

    return false;
}

/*----------------------------------------------------------------------------*/

/* The keys were renewed when this was set, only the timer is set again */
static bool rearm_renew_timer(uint32_t id, void *data) {

    ov_dtls *ssl = (ov_dtls *)data;
    if (!ssl || (0 == id))
        return false;

    return arm_renew_timer(ssl);
}

/*----------------------------------------------------------------------------*/

static bool renew_dtls_keys(uint32_t id, void *data) {

    ov_dtls *ssl = (ov_dtls *)data;
    if (!ssl || (0 == id))
        goto error;

    /* This timer is done. The id of the next one MUST be stored: it used
     * to be lost, so freeing the ov_dtls unset an outdated id and the
     * timer ran with the freed ov_dtls. */

    ssl->dtls.timer.key_renew = OV_TIMER_INVALID;

    if (!renew_cookie_keys(ssl))
        ov_log_error("Failed to renew DTLS cookie keys, keeping the keys");

    ov_dtls_ctx_log_expiry_daily(ssl->dtls.ctx, ssl->config.cert,
                                 &ssl->dtls.expiry_logged_usec);

    if (!arm_renew_timer(ssl)) {

        ov_log_error("Failed to reenable DTLS key renew timer");
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_set_peer(SSL *ssl, const ov_socket_data *peer) {

    return ov_dtls_cookie_set_peer(ssl, peer);
}

/*----------------------------------------------------------------------------*/

static bool path_is_regular_file(const char *path) {

    if (!path || (0 == path[0]))
        return false;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode);
    close(fd);
    return ok;
}

static bool path_is_directory(const char *path) {

    if (!path || (0 == path[0]))
        return false;

    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISDIR(st.st_mode);
    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

int ov_dtls_private_key_open(const char *path) {

    if (!path || (0 == path[0])) {
        errno = EINVAL;
        return -1;
    }

    /* O_NONBLOCK: a FIFO in its place blocks no open (refused below) */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;

    struct stat st = {0};
    if (0 != fstat(fd, &st)) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }

    if (!S_ISREG(st.st_mode)) {
        ov_log_error("Path %s is not a regular file", path);
        close(fd);
        errno = EINVAL;
        return -1;
    }

    /* root:openvocs 0640 (ov_config.sh): of root, the services read it by
     * their group. A key others may access in any way, or its group may
     * write, is refused. Read by a group of a file of another owner (or
     * executable by the group) is too much, but warned of only. */
    if (0 != (st.st_mode & 0027)) {
        ov_log_error("Private key %s has mode %04o: refused, others may "
                     "access it or its group may write it (at most 0640)",
                     path, (unsigned int)(st.st_mode & 0777));
        close(fd);
        errno = EPERM;
        return -1;
    }

    /* Of root (as packaged) or of the user who runs it: another owner may
     * chmod it, read it or swap its contents whenever they like */
    if ((0 != st.st_uid) && (geteuid() != st.st_uid)) {
        ov_log_error("Private key %s is owned by another user (%u): refused "
                     "(of root or the effective user only)",
                     path, (unsigned)st.st_uid);
        close(fd);
        errno = EPERM;
        return -1;
    }

    /* On macOS the mode shows nothing of an ACL, on Linux its mask only:
     * "user:nobody:r" is as 0640 there */
    if (!ov_config_fd_acl_is_private(fd)) {
        ov_log_error("Private key %s has an ACL by which others may access "
                     "it, or which could not be read: refused",
                     path);
        close(fd);
        errno = EPERM;
        return -1;
    }

    bool too_open = (0 != (st.st_mode & 0010)) ||
                    ((0 != (st.st_mode & 0040)) && (0 != st.st_uid));

    if (too_open) {
        ov_log_warning(
            "Private key %s has overly permissive mode %04o "
            "(executable by its group, or readable by the group of a file "
            "which is not of root)",
            path, (unsigned int)(st.st_mode & 0777));
    }

    int flags = fcntl(fd, F_GETFL);
    if ((flags < 0) || (0 != fcntl(fd, F_SETFL, flags & ~O_NONBLOCK))) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_ctx_use_private_key_file(SSL_CTX *ctx, const char *path) {

    if (!ctx || !path) {
        errno = EINVAL;
        return false;
    }

    int fd = ov_dtls_private_key_open(path);
    if (fd < 0)
        return false;

    /* The key read is the one checked: from its descriptor, not by its
     * path again (SSL_CTX_use_PrivateKey_file opens the path anew) */
    BIO *bio = BIO_new_fd(fd, BIO_NOCLOSE);
    EVP_PKEY *pkey = NULL;

    if (bio) {
        pkey = PEM_read_bio_PrivateKey(bio, NULL,
                                       SSL_CTX_get_default_passwd_cb(ctx),
                                       SSL_CTX_get_default_passwd_cb_userdata(
                                           ctx));
        BIO_free(bio);
    }

    close(fd);

    bool ok = pkey && (1 == SSL_CTX_use_PrivateKey(ctx, pkey));
    EVP_PKEY_free(pkey);

    if (!ok)
        errno = EINVAL;

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_ctx_load_certificates(SSL_CTX *ctx, const char *cert,
                                   const char *key, const char *label) {

    if (!ctx || !cert || !key)
        goto error;

    const char *tag = label ? label : "DTLS";

    if (!path_is_regular_file(cert)) {
        ov_log_error("%s certificate path is not a regular file: %s", tag,
                     cert);
        goto error;
    }

    // the reason is the one of openssl, errno says nothing about it
    ERR_clear_error();

    if (SSL_CTX_use_certificate_chain_file(ctx, cert) != 1) {

        log_openssl_error("failed to load certificate", cert);
        goto error;
    }

    /* the key checked (regular file, mode at most 0640) is the one read,
     * from its descriptor */
    if (!ov_dtls_ctx_use_private_key_file(ctx, key)) {

        if (0 != ERR_peek_error()) {
            log_openssl_error("failed to load key", key);
        } else {
            char errbuf[128] = {0};
            ov_log_error("%s failed to load key %s: %s", tag, key,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        }
        goto error;
    }

    if (SSL_CTX_check_private_key(ctx) != 1) {

        log_openssl_error("key does not belong to certificate", cert);
        goto error;
    }

    ov_log_info("%s loaded certificate \n file %s\n key %s\n", tag, cert, key);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Full days left, negative if expired */
static bool days_left(const X509 *cert, int *days) {

    int full = 0;
    int rest = 0;

    if (!cert || (1 != ASN1_TIME_diff(&full, &rest, NULL,
                                      X509_get0_notAfter(cert))))
        return false;

    // (expired since an hour is not 0 days left, since 24 hours is one more)
    *days = ((rest < 0) || (full < 0)) ? full - 1 : full;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The intermediates sent with the certificate of ctx, NULL if none */
static STACK_OF(X509) *chain_of(SSL_CTX *ctx) {

    STACK_OF(X509) *chain = NULL;

    if (1 != SSL_CTX_get0_chain_certs(ctx, &chain))
        return NULL;

    return chain;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_ctx_certificate_days(SSL_CTX *ctx, int *days) {

    if (!ctx || !days)
        return false;

    int first = 0;

    ERR_clear_error();

    if (!days_left(SSL_CTX_get0_certificate(ctx), &first)) {
        ERR_clear_error();
        return false;
    }

    STACK_OF(X509) *chain = chain_of(ctx);

    for (int i = 0; chain && (i < sk_X509_num(chain)); i++) {

        int left = 0;
        if (days_left(sk_X509_value(chain, i), &left) && (left < first))
            first = left;
    }

    ERR_clear_error();
    *days = first;
    return true;
}

/*----------------------------------------------------------------------------*/

/* An intermediate which ends: whether a peer needs it is not known here. One
 * which has a newer one, or trusts another issuer, does not. */
static void log_expiry_of_chain(SSL_CTX *ctx, const char *name) {

    STACK_OF(X509) *chain = chain_of(ctx);

    for (int i = 0; chain && (i < sk_X509_num(chain)); i++) {

        const X509 *cert = sk_X509_value(chain, i);
        char subject[256] = {0};
        int days = 0;

        if (!days_left(cert, &days) ||
            (days >= OV_DTLS_CERTIFICATE_WARNING_DAYS))
            continue;

        // (what cannot be printed is escaped)
        if (!X509_NAME_oneline(X509_get_subject_name(cert), subject,
                               (int)sizeof(subject)))
            subject[0] = 0;

        if (days < 0)
            ov_log_warning("certificate %s: %s of its chain is EXPIRED since "
                           "%i day(s) - peers which need it refuse the "
                           "certificate",
                           name, subject, -1 - days);
        else
            ov_log_warning("certificate %s: %s of its chain expires in %i "
                           "day(s) - peers which need it refuse the "
                           "certificate then",
                           name, subject, days);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_ctx_log_expiry(SSL_CTX *ctx, const char *name) {

    int days = 0;

    if (!ctx)
        return false;

    ERR_clear_error();

    if (!days_left(SSL_CTX_get0_certificate(ctx), &days)) {
        ERR_clear_error();
        return false;
    }

    if (!name)
        name = "";

    if (days < 0)
        ov_log_error("certificate %s is EXPIRED since %i day(s) - a renewed "
                     "one is used once the service is restarted",
                     name, -1 - days);
    else if (days < OV_DTLS_CERTIFICATE_WARNING_DAYS)
        ov_log_warning("certificate %s expires in %i day(s) - a renewed one "
                       "is used once the service is restarted",
                       name, days);
    else
        ov_log_info("certificate %s expires in %i days", name, days);

    log_expiry_of_chain(ctx, name);

    ERR_clear_error();
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_ctx_log_expiry_daily(SSL_CTX *ctx, const char *name,
                                  uint64_t *last_usec) {

    if (!ctx || !last_usec)
        return false;

    const uint64_t day = 24ULL * 3600 * 1000 * 1000;
    const uint64_t now = ov_time_get_current_time_usecs();

    if ((0 != *last_usec) && (now >= *last_usec) && (now - *last_usec < day))
        return false;

    if (!ov_dtls_ctx_log_expiry(ctx, name))
        return false;

    *last_usec = now;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool load_certificates(SSL_CTX *ctx, const ov_dtls_config *config) {

    if (!ctx || !config)
        return false;

    return ov_dtls_ctx_load_certificates(ctx, config->cert, config->key,
                                         "DTLS");
}

/*----------------------------------------------------------------------------*/

static bool
srtp_get_key_length_of_profile(const SRTP_PROTECTION_PROFILE *profile,
                               uint32_t *keylen, uint32_t *saltlen) {

    if (!profile || !keylen || !saltlen || !profile->id)
        return false;

    switch (profile->id) {

    case SRTP_AES128_CM_SHA1_80:
    case SRTP_AES128_CM_SHA1_32:
        *keylen = 16;
        *saltlen = 14;
        return true;

    case SRTP_AEAD_AES_128_GCM:
        *keylen = 16;
        *saltlen = 12;
        return true;

    case SRTP_AEAD_AES_256_GCM:
        *keylen = 32;
        *saltlen = 12;
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

const char *ov_dtls_export_srtp_keys(SSL *ssl, uint32_t *key_len,
                                     uint32_t *salt_len, uint8_t *server_key,
                                     uint8_t *server_salt, uint8_t *client_key,
                                     uint8_t *client_salt) {

    static const char label_extractor_srtp[] = "EXTRACTOR-dtls_srtp";
    uint8_t buffer[2 * OV_DTLS_KEY_MAX + 2 * OV_DTLS_SALT_MAX] = {0};
    const char *name = NULL;

    if (!ssl || !key_len || !salt_len || !server_key || !server_salt ||
        !client_key || !client_salt)
        goto done;

    uint32_t keylen = 0;
    uint32_t saltlen = 0;

    SRTP_PROTECTION_PROFILE *profile = SSL_get_selected_srtp_profile(ssl);
    if (!srtp_get_key_length_of_profile(profile, &keylen, &saltlen))
        goto done;

    if ((keylen > *key_len) || (saltlen > *salt_len))
        goto done;

    /* RFC 5764 §4.2: exact length 2 * (keylen + saltlen) in order:
     * client master key, server master key, client salt, server salt. */
    const size_t size = 2 * ((size_t)keylen + (size_t)saltlen);
    if (size > sizeof(buffer))
        goto done;

    if (1 != SSL_export_keying_material(ssl, buffer, size, label_extractor_srtp,
                                        sizeof(label_extractor_srtp) - 1, NULL,
                                        0, 0))
        goto done;

    *key_len = keylen;
    *salt_len = saltlen;

    const uint8_t *ptr = buffer;
    memcpy(client_key, ptr, keylen);
    ptr += keylen;
    memcpy(server_key, ptr, keylen);
    ptr += keylen;
    memcpy(client_salt, ptr, saltlen);
    ptr += saltlen;
    memcpy(server_salt, ptr, saltlen);

    name = profile->name;

done:
    OPENSSL_cleanse(buffer, sizeof(buffer));
    return name;
}

/*----------------------------------------------------------------------------*/

static bool configure_dtls(ov_dtls *ssl) {

    if (!ssl || !ssl->config.loop || !ssl->config.loop->timer.set)
        goto error;

    if (!ssl->dtls.ctx) {
        ssl->dtls.ctx = SSL_CTX_new(DTLS_server_method());
    }

    if (!ssl->dtls.ctx)
        goto error;

    /* No sessions are resumed: each of them verifies the certificate of the
     * peer. (A client which tried to failed, as there is no session id
     * context.) */
    SSL_CTX_set_options(ssl->dtls.ctx, SSL_OP_NO_TICKET);
    SSL_CTX_set_session_cache_mode(ssl->dtls.ctx, SSL_SESS_CACHE_OFF);

    if (!load_certificates(ssl->dtls.ctx, &ssl->config))
        goto error;

    const char *ca_file = ssl->config.ca.file[0] ? ssl->config.ca.file : NULL;
    const char *ca_path = ssl->config.ca.path[0] ? ssl->config.ca.path : NULL;
    if (ca_file && !path_is_regular_file(ca_file)) {
        ov_log_error("DTLS CA file path is not a regular file: %s", ca_file);
        goto error;
    }
    if (ca_path && !path_is_directory(ca_path)) {
        ov_log_error("DTLS CA path is not a directory: %s", ca_path);
        goto error;
    }
    if (ca_file || ca_path) {
        if (1 != SSL_CTX_load_verify_locations(ssl->dtls.ctx, ca_file, ca_path)) {
            log_openssl_error("failed to load DTLS CA locations",
                              ca_file ? ca_file : ca_path);
            goto error;
        }
    }

    if (!ssl->dtls.cookies) {
        ssl->dtls.cookies = ov_dtls_cookie_store_create();
        if (!ssl->dtls.cookies)
            goto error;
    }

    if (!renew_cookie_keys(ssl))
        goto error;

    if (!ov_dtls_cookie_store_attach(ssl->dtls.cookies, ssl->dtls.ctx))
        goto error;

    if (!ov_pqc_configure_dtls_ctx(ssl->dtls.ctx))
        goto error;

    SSL_CTX_set_cookie_generate_cb(ssl->dtls.ctx, ov_dtls_cookie_generate);
    SSL_CTX_set_cookie_verify_cb(ssl->dtls.ctx, ov_dtls_cookie_verify);
    SSL_CTX_set_stateless_cookie_generate_cb(ssl->dtls.ctx,
                                             ov_dtls_cookie_stateless_generate);
    SSL_CTX_set_stateless_cookie_verify_cb(ssl->dtls.ctx,
                                           ov_dtls_cookie_stateless_verify);

    // 0 is success here
    if (0 !=
        SSL_CTX_set_tlsext_use_srtp(ssl->dtls.ctx, ssl->config.srtp.profile)) {

        log_openssl_error("unusable SRTP profiles", ssl->config.srtp.profile);
        goto error;
    }

    ssl->dtls.timer.key_renew = ssl->config.loop->timer.set(
        ssl->config.loop, ssl->config.dtls.keys.lifetime_usec, ssl,
        renew_dtls_keys);

    if (OV_TIMER_INVALID == ssl->dtls.timer.key_renew)
        goto error;

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #FINGERPRINT
 *
 *      ------------------------------------------------------------------------
 */

/* Writes the fingerprint of RFC 8122 to out:
 *
 *      hash-func SP fingerprint
 *      fingerprint = 2UHEX *(":" 2UHEX)
 *
 * Each byte in upper-case hex, separated by colons. */
static bool fingerprint_format_RFC8122(const char *hash_string,
                                       const unsigned char *digest,
                                       size_t length, char *out, size_t size) {

    if (!hash_string || !digest || (0 == length) || !out)
        return false;

    // name, space, 3 characters each byte (the last one is the 0)
    if (size < strlen(hash_string) + 1 + 3 * length)
        return false;

    int used = snprintf(out, size, "%s ", hash_string);
    if (used < 1)
        return false;

    for (size_t i = 0; i < length; i++) {

        snprintf(out + used, size - (size_t)used, "%02X%s", digest[i],
                 (i + 1 < length) ? ":" : "");
        used += (i + 1 < length) ? 3 : 2;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_x509_fingerprint(const X509 *cert, ov_hash_function hash,
                              char *out, size_t size) {

    unsigned char mdigest[EVP_MAX_MD_SIZE] = {0};
    unsigned int mdigest_size = 0;

    if (!cert || !out || (0 == size))
        return false;

    const char *hash_string = ov_hash_function_to_RFC8122_string(hash);
    const EVP_MD *func = ov_hash_function_to_EVP(hash);

    if (!hash_string || !func)
        return false;

    if (1 != X509_digest(cert, func, mdigest, &mdigest_size))
        return false;

    memset(out, 0, size);
    return fingerprint_format_RFC8122(hash_string, mdigest, mdigest_size, out,
                                      size);
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cert_file_fingerprint(const char *path, ov_hash_function hash,
                                   char *out, size_t size) {

    X509 *x = NULL;
    FILE *fp = NULL;
    int fd = -1;
    bool result = false;

    if (!path || !path[0] || !out || (0 == size))
        goto done;

    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("DTLS cannot open certificate %s | %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto done;
    }

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode)) {
        ov_log_error("DTLS certificate path is not a regular file: %s", path);
        goto done;
    }

    fp = fdopen(fd, "r");
    if (!fp) {
        char errbuf[128] = {0};
        ov_log_error("DTLS cannot fdopen certificate %s | %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto done;
    }
    fd = -1;

    ERR_clear_error();

    if (!PEM_read_X509(fp, &x, NULL, NULL)) {
        log_openssl_error("failed to read certificate", path);
        goto done;
    }

    result = ov_dtls_x509_fingerprint(x, hash, out, size);

done:
    if (fp)
        fclose(fp);
    if (fd >= 0)
        close(fd);
    if (x)
        X509_free(x);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_verify_peer_fingerprint(const X509 *cert,
                                     const char *expected_fingerprint) {

    static const ov_hash_function accepted[] = {OV_HASH_SHA256, OV_HASH_SHA384,
                                                OV_HASH_SHA512};

    if (!cert || !expected_fingerprint || (0 == expected_fingerprint[0]))
        return false;

    const char *space = strchr(expected_fingerprint, ' ');
    if (!space || (0 == space[1]))
        return false;

    ov_hash_function function = OV_HASH_UNSPEC;

    for (size_t i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {

        const char *name = ov_hash_function_to_RFC8122_string(accepted[i]);

        if (name &&
            (strlen(name) == (size_t)(space - expected_fingerprint)) &&
            (0 == strncasecmp(name, expected_fingerprint,
                              (size_t)(space - expected_fingerprint)))) {

            function = accepted[i];
            break;
        }
    }

    if (OV_HASH_UNSPEC == function)
        return false;

    char actual[OV_DTLS_FINGERPRINT_MAX] = {0};
    if (!ov_dtls_x509_fingerprint(cert, function, actual, sizeof(actual)))
        return false;

    const char *actual_hex = strchr(actual, ' ');
    if (!actual_hex || (0 == actual_hex[1]))
        return false;
    actual_hex++;

    const char *expect_hex = space + 1;
    size_t actual_len = strlen(actual_hex);
    if (strlen(expect_hex) != actual_len)
        return false;

    char normalized[OV_DTLS_FINGERPRINT_MAX] = {0};
    if (actual_len >= sizeof(normalized))
        return false;

    for (size_t i = 0; i < actual_len; i++) {
        normalized[i] = (char)toupper((unsigned char)expect_hex[i]);
    }

    return (0 == CRYPTO_memcmp(actual_hex, normalized, actual_len));
}

/*----------------------------------------------------------------------------*/

static long ov_dtls_bio_ctrl(BIO *bio, int cmd, long num, void *ptr) {

    UNUSED(bio);
    UNUSED(num);
    UNUSED(ptr);

    switch (cmd) {
    case BIO_CTRL_FLUSH:
        return 1;
    case BIO_CTRL_WPENDING:
    case BIO_CTRL_PENDING:
        return 0L;
    default:
        break;
    }
    return 0;
}

static int ov_dtls_bio_create_cb(BIO *bio) {

    BIO_set_init(bio, 1);
    BIO_set_data(bio, NULL);
    BIO_set_shutdown(bio, 0);
    return 1;
}

static int ov_dtls_bio_free_cb(BIO *bio) {

    if (!bio)
        return 0;

    BIO_set_data(bio, NULL);
    return 1;
}

BIO_METHOD *ov_dtls_bio_method_create(const char *name,
                                      ov_dtls_bio_write_fn write_fn) {

    if (!write_fn)
        return NULL;

    BIO_METHOD *m = BIO_meth_new(BIO_TYPE_BIO, name ? name : "OV DTLS writer");
    if (!m)
        return NULL;

    BIO_meth_set_write(m, write_fn);
    BIO_meth_set_ctrl(m, ov_dtls_bio_ctrl);
    BIO_meth_set_create(m, ov_dtls_bio_create_cb);
    BIO_meth_set_destroy(m, ov_dtls_bio_free_cb);
    return m;
}

int ov_dtls_bio_write_result_error(BIO *bio, int result, int error) {

    if (!bio)
        return -1;

    BIO_clear_retry_flags(bio);
    if ((result < 0) &&
        ((error == EAGAIN) || (error == EWOULDBLOCK) || (error == EINTR))) {
        BIO_set_retry_write(bio);
    }
    return result;
}

int ov_dtls_bio_write_result(BIO *bio, int result) {

    // errno of the caller, see the requirement in the header
    return ov_dtls_bio_write_result_error(bio, result, errno);
}

/*----------------------------------------------------------------------------*/

static bool create_fingerprint_cert(const char *path, ov_hash_function hash,
                                    char *out) {

    return ov_dtls_cert_file_fingerprint(path, hash, out,
                                         OV_DTLS_FINGERPRINT_MAX);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* Limits what a config asks for. 0 is "not set" and becomes the default. */
static void limit_keys(ov_dtls_config *config) {

    if (0 == config->dtls.keys.quantity)
        config->dtls.keys.quantity = OV_DTLS_KEYS_QUANTITY_DEFAULT;

    if (OV_DTLS_KEYS_QUANTITY_MAX < config->dtls.keys.quantity)
        config->dtls.keys.quantity = OV_DTLS_KEYS_QUANTITY_MAX;

    if (0 == config->dtls.keys.length)
        config->dtls.keys.length = OV_DTLS_KEYS_LENGTH_DEFAULT;

    if (OV_DTLS_KEYS_LENGTH_MIN > config->dtls.keys.length)
        config->dtls.keys.length = OV_DTLS_KEYS_LENGTH_MIN;

    if (OV_DTLS_KEYS_LENGTH_MAX < config->dtls.keys.length)
        config->dtls.keys.length = OV_DTLS_KEYS_LENGTH_MAX;

    if (0 == config->dtls.keys.lifetime_usec)
        config->dtls.keys.lifetime_usec = OV_DTLS_KEYS_LIFETIME_DEFAULT;

    // a timer which is due at once keeps the loop busy
    if (OV_DTLS_KEYS_LIFETIME_MIN > config->dtls.keys.lifetime_usec)
        config->dtls.keys.lifetime_usec = OV_DTLS_KEYS_LIFETIME_MIN;
}

/*----------------------------------------------------------------------------*/

/* A number of a config as unsigned integer.
 * No number, negative, not finite: 0 (not set).
 * When clamp_to_max is true, values >= max clamp to max; when false,
 * values > max return 0 (so the caller can apply its own defaults). */
static uint64_t number_from_value(const ov_value *value, uint64_t max,
                                 bool clamp_to_max) {

    if (!ov_value_is_number(value))
        return 0;

    double number = ov_value_get_number(value);

    if (!isfinite(number))
        return 0;

    if (clamp_to_max) {
        if (!(number >= 1.0))
            return 0;
        if (number >= (double)max)
            return max;
    } else {
        if (!(number >= 0.0) || (number > (double)max))
            return 0;
    }

    return (uint64_t)number;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_config_parse_object(const ov_value *conf, const char *keys_subkey,
                                 const char *default_srtp,
                                 bool apply_key_limits, ov_dtls_config *out) {

    if (!conf || !out)
        goto error;

    *out = (ov_dtls_config){0};

    /*
     *      We perform a read access on the cert and key,
     *      to ensure the config is valid.
     */

    const char *cert =
        ov_value_get_string(ov_value_object_get(conf, OV_KEY_CERTIFICATE));

    const char *key = ov_value_get_string(ov_value_object_get(conf, OV_KEY_KEY));

    if (!cert || !key) {
        ov_log_error("SSL JSON config without cert or key");
        goto error;
    }

    int bytes = 0;

    const char *error = ov_file_read_check(cert);

    if (error || !path_is_regular_file(cert)) {
        ov_log_error("SSL config cannot read certificate "
                     "at %s error %s",
                     cert, error ? error : "not a regular file");
        goto error;
    }

    error = ov_file_read_check(key);

    int key_fd = error ? -1 : ov_dtls_private_key_open(key);

    if (key_fd < 0) {
        // of ov_dtls_private_key_open, which logs what it refuses a key for
        int err = errno;
        char errbuf[128] = {0};
        ov_log_error("SSL config cannot read key "
                     "at %s error %s",
                     key,
                     error ? error
                           : ov_arch_strerror(err, errbuf, sizeof(errbuf)));
        goto error;
    }

    close(key_fd);

    bytes = snprintf(out->cert, sizeof(out->cert), "%s", cert);
    if ((bytes < 0) || ((size_t)bytes >= sizeof(out->cert)))
        goto error;

    bytes = snprintf(out->key, sizeof(out->key), "%s", key);
    if ((bytes < 0) || ((size_t)bytes >= sizeof(out->key)))
        goto error;

    const char *string =
        ov_value_get_string(ov_value_object_get(conf, OV_KEY_CA_FILE));

    if (string) {

        error = ov_file_read_check(string);

        if (error || !path_is_regular_file(string)) {
            ov_log_error("SSL config cannot read CA FILE "
                         "at %s error %s",
                         string, error ? error : "not a regular file");
            goto error;
        }

        bytes = snprintf(out->ca.file, sizeof(out->ca.file), "%s", string);
        if ((bytes < 0) || ((size_t)bytes >= sizeof(out->ca.file)))
            goto error;
    }

    string = ov_value_get_string(ov_value_object_get(conf, OV_KEY_CA_PATH));

    if (string) {

        error = ov_file_read_check(string);

        if (!error) {

            ov_log_error("SSL config wrong path for CA PATH "
                         "at %s (expected directory)",
                         string);
            goto error;

        } else if (0 != strcmp(error, OV_FILE_IS_DIR)) {

            ov_log_error("SSL config wrong path for CA PATH "
                         "at %s error %s",
                         string, error);
            goto error;
        }

        bytes = snprintf(out->ca.path, sizeof(out->ca.path), "%s", string);
        if ((bytes < 0) || ((size_t)bytes >= sizeof(out->ca.path)))
            goto error;
    }

    string = ov_value_get_string(ov_value_object_get(conf, "srtp"));
    if (!string)
        string = default_srtp;

    if (string) {
        bytes =
            snprintf(out->srtp.profile, sizeof(out->srtp.profile), "%s", string);
        if ((bytes < 0) || ((size_t)bytes >= sizeof(out->srtp.profile)))
            goto error;
    }

    const ov_value *keys =
        keys_subkey ? ov_value_object_get(conf, keys_subkey) : NULL;

    if (keys) {

        /* OV_KEY_QUANTITY is misspelled ("quantiy"), so check "quantity" first
         * and fall back to OV_KEY_QUANTITY for backwards compatibility. */
        const ov_value *quantity = ov_value_object_get(keys, "quantity");
        if (!quantity)
            quantity = ov_value_object_get(keys, OV_KEY_QUANTITY);

        const ov_value *lifetime = ov_value_object_get(keys, "lifetime usec");
        if (!lifetime)
            lifetime = ov_value_object_get(keys, OV_KEY_LIFETIME);

        // 2^53: every integer up to it is represented exactly by double
        const uint64_t double_int_max = UINT64_C(1) << 53;

        out->dtls.keys.quantity = (size_t)number_from_value(
            quantity,
            apply_key_limits ? OV_DTLS_KEYS_QUANTITY_MAX : double_int_max,
            apply_key_limits);

        out->dtls.keys.length = (size_t)number_from_value(
            ov_value_object_get(keys, OV_KEY_LENGTH),
            apply_key_limits ? OV_DTLS_KEYS_LENGTH_MAX : double_int_max,
            apply_key_limits);

        out->dtls.keys.lifetime_usec =
            number_from_value(lifetime, double_int_max, apply_key_limits);
    }

    if (apply_key_limits)
        limit_keys(out);

    return true;

error:
    if (out)
        *out = (ov_dtls_config){0};
    return false;
}

/*----------------------------------------------------------------------------*/

ov_dtls_config ov_dtls_config_from_value(const ov_value *input) {

    ov_dtls_config out = (ov_dtls_config){0};
    if (!input)
        return out;

    const ov_value *conf = ov_value_pointer_get(
        input, "/" OV_KEY_INTERCONNECT "/" OV_KEY_TLS "/" OV_KEY_DTLS);

    if (!conf)
        conf = input;

    ov_dtls_config_parse_object(conf, OV_KEY_KEYS, NULL, true, &out);
    return out;
}

/*----------------------------------------------------------------------------*/

ov_dtls *ov_dtls_create(ov_dtls_config config) {

    ov_dtls *self = NULL;

    if (!config.loop)
        goto error;

    if (0 == config.cert[0])
        goto error;

    if (0 == config.key[0])
        goto error;

    self = calloc(1, sizeof(ov_dtls));
    if (!self)
        goto error;

    if (0 == config.srtp.profile[0])
        snprintf(config.srtp.profile, OV_DTLS_PROFILE_MAX,
                 OV_DTLS_SRTP_PROFILES);

    limit_keys(&config);

    if (0 == config.reconnect_interval_usec)
        config.reconnect_interval_usec = OV_DTLS_RECONNECT_DEFAULT;

    self->config = config;

    /* openssl initializes itself (since 1.1.0), nothing to do here */

    if (!configure_dtls(self))
        goto error;

    ov_dtls_ctx_log_expiry_daily(self->dtls.ctx, self->config.cert,
                                 &self->dtls.expiry_logged_usec);

    if (!create_fingerprint_cert(self->config.cert, OV_HASH_SHA256,
                                 self->fingerprint))
        goto error;

    return self;
error:
    ov_dtls_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_dtls *ov_dtls_free(ov_dtls *self) {

    if (!self)
        goto error;

    // no more key renewal for this instance
    if (OV_TIMER_INVALID != self->dtls.timer.key_renew) {
        if (self->config.loop && self->config.loop->timer.unset)
            self->config.loop->timer.unset(self->config.loop,
                                           self->dtls.timer.key_renew, NULL);
    }

    self->dtls.timer.key_renew = OV_TIMER_INVALID;

    if (self->dtls.ctx) {

        /* Streams created from the context keep it alive. They MUST NOT
         * find this instance's cookie store any more: no cookies from now on. */
        ov_dtls_cookie_store_attach(NULL, self->dtls.ctx);

        SSL_CTX_free(self->dtls.ctx);
        self->dtls.ctx = NULL;
    }

    /* openssl itself is left alone: it belongs to the process, not to this
     * instance. This used to clean up openssl for everybody. */

    self->dtls.cookies = ov_dtls_cookie_store_free(self->dtls.cookies);

    self = ov_data_pointer_free(self);

error:
    return self;
}

/*----------------------------------------------------------------------------*/

const char *ov_dtls_get_fingerprint(const ov_dtls *ssl) {

    if (!ssl)
        goto error;

    return ssl->fingerprint;

error:
    return NULL;
}

/*---------------------------------------------------------------------------*/

const char *ov_dtls_type_to_string(ov_dtls_type type) {

    const char *out = NULL;

    switch (type) {

    case OV_DTLS_ACTIVE:
        out = OV_KEY_ACTIVE;
        break;

    case OV_DTLS_PASSIVE:
        out = OV_KEY_PASSIVE;
        break;

    default:
        out = OV_KEY_UNSET;
        break;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

SSL_CTX *ov_dtls_get_ctx(ov_dtls *self) {

    if (!self)
        return NULL;

    /* No timer to renew the keys (neither it nor its retry could be set):
     * they are overdue, renewed and the timer is tried again here, at the
     * next handshake */
    if ((OV_TIMER_INVALID == self->dtls.timer.key_renew) &&
        self->dtls.ctx && self->config.loop) {

        if (!renew_cookie_keys(self))
            ov_log_error("Failed to renew DTLS cookie keys, keeping the keys");
        (void)arm_renew_timer(self);
    }

    return self->dtls.ctx;
}

/*----------------------------------------------------------------------------*/

const char *ov_dtls_get_srtp_profile(ov_dtls *self) {

    if (!self)
        return NULL;
    return self->config.srtp.profile;
}

/*----------------------------------------------------------------------------*/
const char *ov_dtls_get_verify_file(ov_dtls *self) {

    if (!self)
        return NULL;
    return self->config.ca.file;
}

/*----------------------------------------------------------------------------*/

const char *ov_dtls_get_verify_path(ov_dtls *self) {

    if (!self)
        return NULL;
    return self->config.ca.path;
}

/*----------------------------------------------------------------------------*/

static pthread_once_t g_bio_filter_ex_once = PTHREAD_ONCE_INIT;
static int g_bio_filter_ex_idx = -1;

static void bio_filter_ex_free(void *parent, void *ptr, CRYPTO_EX_DATA *ad,
                               int idx, long argl, void *argp) {

    UNUSED(parent);
    UNUSED(ad);
    UNUSED(idx);
    UNUSED(argl);
    UNUSED(argp);

    ov_dtls_bio_filter *filter = (ov_dtls_bio_filter *)ptr;
    if (!filter)
        return;

    if (0 != pthread_mutex_lock(&filter->lock))
        return;

    if (filter->active_bios > 0)
        filter->active_bios--;

    if ((0 == filter->users) && (0 == filter->active_bios) && filter->method) {
        BIO_meth_free(filter->method);
        filter->method = NULL;
    }

    pthread_mutex_unlock(&filter->lock);
}

static void bio_filter_ex_init(void) {
    g_bio_filter_ex_idx =
        BIO_get_ex_new_index(0, NULL, NULL, NULL, bio_filter_ex_free);
}

bool ov_dtls_bio_filter_init(ov_dtls_bio_filter *filter) {

    bool result = false;

    if (!filter || !filter->write_fn)
        return false;

    pthread_once(&g_bio_filter_ex_once, bio_filter_ex_init);

    if (0 != pthread_mutex_lock(&filter->lock))
        return false;

    if (!filter->method) {
        filter->method =
            ov_dtls_bio_method_create(filter->name, filter->write_fn);
        if (!filter->method)
            goto done;
        filter->users = 0;
        filter->active_bios = 0;
    }

    filter->users++;
    result = true;

done:
    pthread_mutex_unlock(&filter->lock);
    return result;
}

/*----------------------------------------------------------------------------*/

void ov_dtls_bio_filter_deinit(ov_dtls_bio_filter *filter) {

    if (!filter)
        return;

    if (0 != pthread_mutex_lock(&filter->lock))
        return;

    if (filter->users > 0)
        filter->users--;

    if ((0 == filter->users) && (0 == filter->active_bios) && filter->method) {
        BIO_meth_free(filter->method);
        filter->method = NULL;
    }

    pthread_mutex_unlock(&filter->lock);
}

/*----------------------------------------------------------------------------*/

BIO *ov_dtls_bio_filter_create_bio(ov_dtls_bio_filter *filter,
                                   void *user_data) {

    if (!filter)
        return NULL;

    pthread_once(&g_bio_filter_ex_once, bio_filter_ex_init);

    BIO *bio = NULL;

    if (0 == pthread_mutex_lock(&filter->lock)) {
        if ((0 < filter->users) && filter->method) {
            bio = BIO_new(filter->method);
            if (bio) {
                if ((g_bio_filter_ex_idx >= 0) &&
                    (1 == BIO_set_ex_data(bio, g_bio_filter_ex_idx, filter))) {
                    filter->active_bios++;
                } else {
                    BIO_free(bio);
                    bio = NULL;
                }
            }
        }
        pthread_mutex_unlock(&filter->lock);
    }

    if (!bio)
        return NULL;

    BIO_set_data(bio, user_data);
    return bio;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_is_client_hello(const uint8_t *buffer, size_t size) {

    /* DTLS record header (13 B) + the type of the first handshake message */
    if (!buffer || (size < 14))
        return false;

    /* ContentType = handshake (22), a DTLS record version (0xfe..),
     * epoch == 0, HandshakeType = client_hello (1) */
    return (22 == buffer[0]) && (0xfe == buffer[1]) && (0 == buffer[3]) &&
           (0 == buffer[4]) && (1 == buffer[13]);
}

/*----------------------------------------------------------------------------*/

const uint8_t *ov_dtls_client_hello_random(const uint8_t *buffer, size_t size) {

    /* DTLS record header (13 B) + handshake header (12 B) + legacy_version
     * (2 B) + random (32 B) = 59 B */
    if (!ov_dtls_is_client_hello(buffer, size) ||
        (size < 27 + OV_DTLS_CLIENT_RANDOM_SIZE))
        return NULL;

    // fragment_offset == 0: the fragment which holds the random
    if ((0 != buffer[19]) || (0 != buffer[20]) || (0 != buffer[21]))
        return NULL;

    /* Record and fragment hold version and random: what follows a shorter
     * one is part of the next record of the datagram */
    size_t rec_len = ((size_t)buffer[11] << 8) | (size_t)buffer[12];
    size_t frag_len = ((size_t)buffer[22] << 16) | ((size_t)buffer[23] << 8) |
                      (size_t)buffer[24];

    if ((13 + rec_len > size) || (12 + frag_len > rec_len) ||
        (frag_len < 2 + OV_DTLS_CLIENT_RANDOM_SIZE))
        return NULL;

    return buffer + 27;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_client_hello_cookie(const uint8_t *buffer, size_t size,
                                 uint16_t *message_seq, const uint8_t **cookie,
                                 size_t *length) {

    /* DTLS record header (13 B) + handshake header (12 B) */
    if (!ov_dtls_is_client_hello(buffer, size) || (size < 25))
        return false;

    // the record was received in full, and holds the handshake header
    size_t rec_len = ((size_t)buffer[11] << 8) | (size_t)buffer[12];
    if ((rec_len < 12) || (13 + rec_len > size))
        return false;

    const uint8_t *hs = buffer + 13;

    // fragment_offset == 0: the fragment which holds the cookie
    if ((0 != hs[6]) || (0 != hs[7]) || (0 != hs[8]))
        return false;

    size_t frag_len =
        ((size_t)hs[9] << 16) | ((size_t)hs[10] << 8) | (size_t)hs[11];
    if (12 + frag_len > rec_len)
        return false;

    const uint8_t *body = hs + 12;

    /* legacy_version (2) + random (32) + session_id length (1) */
    if (frag_len < 35)
        return false;

    size_t at = 34 + 1 + (size_t)body[34];

    // the cookie length
    if (at + 1 > frag_len)
        return false;

    size_t cookie_len = body[at];
    at += 1;

    if (at + cookie_len > frag_len)
        return false;

    if (message_seq)
        *message_seq = (uint16_t)(((uint16_t)hs[4] << 8) | hs[5]);

    if (cookie)
        *cookie = (0 == cookie_len) ? NULL : body + at;

    if (length)
        *length = cookie_len;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_starts_other_handshake(const SSL *ssl, const uint8_t *buffer,
                                    size_t size) {

    uint8_t own[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};
    uint16_t message_seq = 0;

    if (!ssl || SSL_is_init_finished(ssl) || ov_dtls_cookie_is_returned(ssl))
        return false;

    const uint8_t *random = ov_dtls_client_hello_random(buffer, size);

    if (!random ||
        !ov_dtls_client_hello_cookie(buffer, size, &message_seq, NULL, NULL) ||
        (0 != message_seq))
        return false;

    // (no random yet, as fragments are missing: it starts again)
    return (sizeof(own) != SSL_get_client_random(ssl, own, sizeof(own))) ||
           (0 != memcmp(own, random, sizeof(own)));
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_client_hello_offers_dtls13(const uint8_t *buffer, size_t size) {

    /* DTLS record header (13 B) + handshake header (12 B) +
     * ClientHello fixed fields: version (2) + random (32) = 59 B minimum. */
    if (!buffer || (size < 59))
        return false;

    /* ContentType = handshake (22), DTLS 1.0/1.2 record version, epoch == 0 */
    if ((22 != buffer[0]) || (0xfe != buffer[1]) ||
        ((0xff != buffer[2]) && (0xfd != buffer[2])) || (0 != buffer[3]) ||
        (0 != buffer[4]))
        return false;

    uint16_t rec_len = (uint16_t)(((uint16_t)buffer[11] << 8) | buffer[12]);
    if ((rec_len < 12) || (13u + (size_t)rec_len > size))
        return false;

    const uint8_t *hs = buffer + 13;
    /* HandshakeType = client_hello (1), fragment_offset == 0 */
    if (1 != hs[0])
        return false;
    if ((0 != hs[6]) || (0 != hs[7]) || (0 != hs[8]))
        return false;

    uint32_t msg_len = ((uint32_t)hs[1] << 16) | ((uint32_t)hs[2] << 8) |
                       (uint32_t)hs[3];
    uint32_t frag_len = ((uint32_t)hs[9] << 16) | ((uint32_t)hs[10] << 8) |
                        (uint32_t)hs[11];
    if ((frag_len < 34) || (frag_len > msg_len) ||
        (12u + (size_t)frag_len > (size_t)rec_len))
        return false;

    const uint8_t *p = hs + 12;
    const uint8_t *end = p + frag_len;

    /* legacy_version (2) must be DTLS 1.2 (0xfe 0xfd) for DTLS 1.3 */
    if ((0xfe != p[0]) || (0xfd != p[1]))
        return false;

    /* legacy_version (2) + random (32) */
    p += 34;

    /* session_id (1-byte len) */
    if ((p >= end) || ((size_t)(end - p) < 1u + p[0]))
        return false;
    p += 1u + p[0];

    /* cookie (1-byte len) */
    if ((p >= end) || ((size_t)(end - p) < 1u + p[0]))
        return false;
    p += 1u + p[0];

    /* cipher_suites (2-byte len, even) */
    if ((size_t)(end - p) < 2)
        return false;
    uint16_t cs_len = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
    p += 2;
    if ((0 != (cs_len & 1u)) || ((size_t)(end - p) < cs_len))
        return false;

    bool has_tls13_cipher = false;
    for (size_t i = 0; i + 1 < cs_len; i += 2) {
        if ((0x13 == p[i]) && (p[i + 1] >= 0x01) && (p[i + 1] <= 0x05)) {
            has_tls13_cipher = true;
            break;
        }
    }
    p += cs_len;

    if (!has_tls13_cipher)
        return false;

    const bool fragmented = (frag_len < msg_len);
    if (fragmented && (msg_len > 16384u))
        return false;

    /* compression_methods (1-byte len): RFC 8446 / RFC 9147 requires a single
     * null compression method (0x01 0x00) for TLS 1.3 / DTLS 1.3. */
    if ((p >= end) || ((size_t)(end - p) < 1u + p[0])) {
        return fragmented && (frag_len >= 512u);
    }
    if ((1u != p[0]) || (0x00 != p[1]))
        return false;
    p += 2;

    /* extensions (2-byte total len) */
    if ((size_t)(end - p) < 2) {
        return fragmented && (frag_len >= 512u);
    }
    uint16_t ext_total = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
    p += 2;

    size_t avail = (size_t)(end - p);
    if (!fragmented && (avail < ext_total))
        return false;

    size_t scan_len = (avail < ext_total) ? avail : ext_total;
    const uint8_t *ext_end = p + scan_len;

    while ((size_t)(ext_end - p) >= 4) {
        uint16_t ext_type = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
        uint16_t ext_len = (uint16_t)(((uint16_t)p[2] << 8) | p[3]);
        p += 4;
        if ((size_t)(ext_end - p) < ext_len) {
            /* Fragment boundary inside an extension (e.g. PQC X25519MLKEM768
             * key_share > MTU): only allow if total extensions extend beyond
             * this fragment and fragment 1 is non-trivial. */
            if (fragmented && (avail < ext_total) && (frag_len >= 512u))
                return true;
            return false;
        }

        /* supported_versions extension (0x002b) */
        if (0x002b == ext_type) {
            if ((ext_len < 3) || (ext_len - 1u != p[0]) || (0 != (p[0] & 1u)))
                return false;
            for (size_t i = 1; i + 1 < ext_len; i += 2) {
                if ((0xfe == p[i]) && (0xfc == p[i + 1]))
                    return true;
            }
            return false;
        }

        p += ext_len;
    }

    /* Fragmented ClientHello where extensions continue in subsequent fragments
     * and supported_versions was not yet encountered in fragment 1. */
    if (fragmented && (avail < ext_total) && (frag_len >= 512u))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/
