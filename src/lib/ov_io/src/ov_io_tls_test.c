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
        @file           ov_io_tls_test.c

        @date           2026-12-10

        Tests of the functions of ov_io_tls.c, in addition to what
        ov_io_test.c tests of them over the interface of ov_io.

        TLS is done over socketpairs: one end is a connection of the io,
        whose handler (tls_event) is called by the test, the other end a
        plain OpenSSL peer of the test. Both are nonblocking and stepped in
        turn, nothing waits for time to pass.

        ------------------------------------------------------------------------
*/
#include <stdbool.h>

/* A peer which is gone, but not yet known by the look of tls_event before
 * its flush (it goes between the look and the write) */
static bool tls_test_peer_may_read(int socket);
#define TLS_PEER_MAY_READ(socket) tls_test_peer_may_read(socket)

#include "ov_io_tls.c"
#include <ov_test/testrun.h>

#include <ov_test/ov_test.h>

#include <openssl/ec.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>
#include <signal.h>
#include <time.h>

#define DOMAIN_ONE "one.test"
#define DOMAIN_TWO "two.test"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST DIRECTORY AND CERTIFICATES
 *
 *      Created by the test and removed by it. Each certificate is self
 *      signed and its own CA.
 *
 *      ------------------------------------------------------------------------
 */

static char test_dir[PATH_MAX] = {0};

// directories with domain configs
static char dir_domains[PATH_MAX] = {0};
static char dir_two_defaults[PATH_MAX] = {0};
static char dir_wrong_key[PATH_MAX] = {0};

static char cert_one[PATH_MAX] = {0};
static char key_one[PATH_MAX] = {0};
static char cert_two[PATH_MAX] = {0};
static char key_two[PATH_MAX] = {0};

// for the IP address 127.0.0.1
static char cert_ip[PATH_MAX] = {0};
static char key_ip[PATH_MAX] = {0};

// for the DNS name "127.0.0.1"
static char cert_ip_as_name[PATH_MAX] = {0};
static char key_ip_as_name[PATH_MAX] = {0};

// for "o*.test"
static char cert_partial[PATH_MAX] = {0};
static char key_partial[PATH_MAX] = {0};

// for "*.sub.test"
static char cert_wildcard[PATH_MAX] = {0};
static char key_wildcard[PATH_MAX] = {0};

static char file_garbage[PATH_MAX] = {0};
static char file_missing[PATH_MAX] = {0};

static char created_files[32][PATH_MAX] = {0};
static size_t created_files_count = 0;

/*----------------------------------------------------------------------------*/

/* The path of a file of the test, which is removed at the end */
static bool test_file(char *out, const char *dir, const char *name) {

    int bytes = snprintf(out, PATH_MAX, "%s/%s", dir, name);

    if ((bytes < 1) || (bytes >= PATH_MAX) || (created_files_count >= 32))
        return false;

    memcpy(created_files[created_files_count++], out, (size_t)bytes + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool test_subdir(char *out, const char *name) {

    int bytes = snprintf(out, PATH_MAX, "%s/%s", test_dir, name);

    if ((bytes < 1) || (bytes >= PATH_MAX))
        return false;

    return 0 == mkdir(out, 0700);
}

/*----------------------------------------------------------------------------*/

static bool write_certificate(const char *name, const char *san,
                              const char *cert_path, const char *key_path) {

    /* A self signed certificate for name with the subject alternative
     * name san, valid from yesterday for a year, which is its own CA. */

    bool result = false;

    EVP_PKEY *pkey = NULL;
    X509 *x509 = NULL;
    FILE *fp = NULL;

    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);
    if (!pctx)
        goto done;

    if (1 != EVP_PKEY_keygen_init(pctx))
        goto done;
    if (1 != EVP_PKEY_CTX_set_ec_paramgen_curve_nid(pctx, NID_X9_62_prime256v1))
        goto done;
    if (1 != EVP_PKEY_keygen(pctx, &pkey))
        goto done;

    x509 = X509_new();
    if (!x509)
        goto done;

    X509_set_version(x509, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x509), (long)time(NULL));
    X509_gmtime_adj(X509_getm_notBefore(x509), -24 * 3600);
    X509_gmtime_adj(X509_getm_notAfter(x509), 365 * 24 * 3600);
    X509_set_pubkey(x509, pkey);

    X509_NAME *subject = X509_NAME_new();
    X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                               (const unsigned char *)name, -1, -1, 0);
    X509_set_subject_name(x509, subject);
    X509_set_issuer_name(x509, subject);
    X509_NAME_free(subject);

    X509V3_CTX v3 = {0};
    X509V3_set_ctx_nodb(&v3);
    X509V3_set_ctx(&v3, x509, x509, NULL, NULL, 0);

    X509_EXTENSION *ext =
        X509V3_EXT_conf_nid(NULL, &v3, NID_basic_constraints, "CA:TRUE");
    if (!ext)
        goto done;
    X509_add_ext(x509, ext, -1);
    X509_EXTENSION_free(ext);

    ext = X509V3_EXT_conf_nid(NULL, &v3, NID_subject_alt_name, san);
    if (!ext)
        goto done;
    X509_add_ext(x509, ext, -1);
    X509_EXTENSION_free(ext);

    if (0 == X509_sign(x509, pkey, EVP_sha256()))
        goto done;

    fp = fopen(cert_path, "w");
    if (!fp)
        goto done;
    if (1 != PEM_write_X509(fp, x509))
        goto done;
    fclose(fp);

    // a private key others may read is refused (ov_io)
    int key_fd = open(key_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    fp = (0 <= key_fd) ? fdopen(key_fd, "w") : NULL;
    if (!fp) {
        if (0 <= key_fd)
            close(key_fd);
        goto done;
    }
    if (1 != PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL))
        goto done;

    result = true;

done:
    if (fp)
        fclose(fp);
    if (x509)
        X509_free(x509);
    if (pkey)
        EVP_PKEY_free(pkey);
    if (pctx)
        EVP_PKEY_CTX_free(pctx);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool write_domain_config(const char *dir, const char *file,
                                const char *name, const char *cert,
                                const char *key, bool is_default) {

    char path[PATH_MAX] = {0};

    if (!test_file(path, dir, file))
        return false;

    ov_value *conf = ov_value_object();
    ov_value *certificate = ov_value_object();

    bool result =
        ov_value_object_set(conf, OV_KEY_CERTIFICATE, certificate) &&
        ov_value_object_set(conf, OV_KEY_NAME, ov_value_string(name)) &&
        ov_value_object_set(conf, OV_KEY_PATH, ov_value_string(test_dir)) &&
        ov_value_object_set(certificate, OV_KEY_FILE, ov_value_string(cert)) &&
        ov_value_object_set(certificate, OV_KEY_KEY, ov_value_string(key));

    if (result && is_default)
        result = ov_value_object_set(conf, OV_KEY_DEFAULT, ov_value_true());

    if (result)
        result = ov_value_json_write_file(path, conf, false);

    conf = ov_value_free(conf);
    return result;
}

/*----------------------------------------------------------------------------*/

int tls_init(void) {

    /* The test peers write to connections which the io closed */
    signal(SIGPIPE, SIG_IGN);

    const char *tmp = getenv("TMPDIR");
    if (!tmp || (0 == tmp[0]))
        tmp = "/tmp";

    int bytes = snprintf(test_dir, PATH_MAX, "%s/ov_io_tls_test_XXXXXX", tmp);
    testrun((bytes > 0) && (bytes < PATH_MAX));
    testrun(NULL != mkdtemp(test_dir));

    testrun(test_file(cert_one, test_dir, "one.crt"));
    testrun(test_file(key_one, test_dir, "one.key"));
    testrun(test_file(cert_two, test_dir, "two.crt"));
    testrun(test_file(key_two, test_dir, "two.key"));
    testrun(test_file(cert_ip, test_dir, "ip.crt"));
    testrun(test_file(key_ip, test_dir, "ip.key"));
    testrun(test_file(cert_ip_as_name, test_dir, "ip_as_name.crt"));
    testrun(test_file(key_ip_as_name, test_dir, "ip_as_name.key"));
    testrun(test_file(cert_partial, test_dir, "partial.crt"));
    testrun(test_file(key_partial, test_dir, "partial.key"));
    testrun(test_file(cert_wildcard, test_dir, "wildcard.crt"));
    testrun(test_file(key_wildcard, test_dir, "wildcard.key"));
    testrun(test_file(file_garbage, test_dir, "garbage.pem"));

    bytes = snprintf(file_missing, PATH_MAX, "%s/missing.pem", test_dir);
    testrun((bytes > 0) && (bytes < PATH_MAX));

    testrun(write_certificate(DOMAIN_ONE, "DNS:" DOMAIN_ONE, cert_one, key_one));
    testrun(write_certificate(DOMAIN_TWO, "DNS:" DOMAIN_TWO, cert_two, key_two));
    testrun(write_certificate("ip", "IP:127.0.0.1", cert_ip, key_ip));
    testrun(write_certificate("ip as name", "DNS:127.0.0.1", cert_ip_as_name,
                              key_ip_as_name));
    testrun(write_certificate("partial", "DNS:o*.test", cert_partial,
                              key_partial));
    testrun(write_certificate("wildcard", "DNS:*.sub.test", cert_wildcard,
                              key_wildcard));

    FILE *fp = fopen(file_garbage, "w");
    testrun(fp);
    testrun(0 < fputs("-----BEGIN CERTIFICATE-----\nnone\n", fp));
    testrun(0 == fclose(fp));

    /* The certificates are not within the directories of the domain
     * configs: ov_domain_load reads each file of a directory. */

    testrun(test_subdir(dir_domains, "domains"));
    testrun(write_domain_config(dir_domains, "one", DOMAIN_ONE, cert_one,
                                key_one, false));
    testrun(write_domain_config(dir_domains, "two", DOMAIN_TWO, cert_two,
                                key_two, true));

    testrun(test_subdir(dir_two_defaults, "two_defaults"));
    testrun(write_domain_config(dir_two_defaults, "one", DOMAIN_ONE, cert_one,
                                key_one, true));
    testrun(write_domain_config(dir_two_defaults, "two", DOMAIN_TWO, cert_two,
                                key_two, true));

    testrun(test_subdir(dir_wrong_key, "wrong_key"));
    testrun(write_domain_config(dir_wrong_key, "one", DOMAIN_ONE, cert_one,
                                key_two, false));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int tls_deinit(void) {

    testrun(0 != test_dir[0]);

    for (size_t i = 0; i < created_files_count; i++)
        testrun(0 == unlink(created_files[i]));

    created_files_count = 0;

    testrun(0 == rmdir(dir_domains));
    testrun(0 == rmdir(dir_two_defaults));
    testrun(0 == rmdir(dir_wrong_key));
    testrun(0 == rmdir(test_dir));
    test_dir[0] = 0;

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

typedef struct record {

    ov_io *io;

    int accepted;
    int closed;
    int connected;
    int io_calls;

    int socket;

    size_t bytes;
    char data[64];
    char domain[64];

} record;

/*----------------------------------------------------------------------------*/

static bool record_accept(void *userdata, int listener, int socket) {

    UNUSED(listener);

    record *r = (record *)userdata;
    r->accepted++;
    r->socket = socket;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool record_io(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer buffer) {

    record *r = (record *)userdata;
    r->io_calls++;
    r->socket = socket;
    r->bytes += buffer.length;

    memset(r->data, 0, sizeof(r->data));
    memcpy(r->data, buffer.start,
           (buffer.length < sizeof(r->data) - 1) ? buffer.length
                                                 : sizeof(r->data) - 1);

    snprintf(r->domain, sizeof(r->domain), "%s", domain ? domain : "(null)");
    return true;
}

/*----------------------------------------------------------------------------*/

static void record_close(void *userdata, int socket) {

    UNUSED(socket);

    record *r = (record *)userdata;
    r->closed++;
    return;
}

/*----------------------------------------------------------------------------*/

static void record_connected(void *userdata, int socket) {

    record *r = (record *)userdata;
    r->connected++;
    r->socket = socket;
    return;
}

/*----------------------------------------------------------------------------*/

static ov_io_callback record_callbacks(record *r) {

    return (ov_io_callback){.userdata = r,
                            .accept = record_accept,
                            .io = record_io,
                            .close = record_close,
                            .connected = record_connected};
}

/*----------------------------------------------------------------------------*/

static ov_io *io_open(ov_event_loop **loop, const char *domains) {

    *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    if (!*loop)
        return NULL;

    ov_io_config config = {.loop = *loop};

    if (domains)
        strncpy(config.domain.path, domains, PATH_MAX - 1);

    return ov_io_create(config);
}

/*----------------------------------------------------------------------------*/

static bool has_connection(ov_io *io, int socket) {

    return NULL != ov_dict_get(io->connections, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

static bool nonblocking_pair(int sp[2]) {

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return false;

    if (ov_socket_ensure_nonblocking(sp[0]) &&
        ov_socket_ensure_nonblocking(sp[1]))
        return true;

    close(sp[0]);
    close(sp[1]);
    return false;
}

/*----------------------------------------------------------------------------*/

/* A connection of the io at one end of a socketpair, without TLS */
static Connection *plain_connection(ov_io *io, record *r, int *peer) {

    int sp[2] = {-1, -1};

    if (!nonblocking_pair(sp))
        return NULL;

    Connection *conn = connection_create(io, sp[0], io_stream_ssl);
    if (!conn) {
        close(sp[0]);
        close(sp[1]);
        return NULL;
    }

    conn->type = OV_IO_CONNECTION;

    if (r)
        conn->config.callbacks = record_callbacks(r);

    *peer = sp[1];
    return conn;
}

/*----------------------------------------------------------------------------*/

/* A connection as accept_tls_base creates it, at one end of a socketpair */
static Connection *server_connection(ov_io *io, record *r, SSL_CTX *ctx,
                                     ConnectionType type, int *peer) {

    Connection *conn = plain_connection(io, r, peer);
    if (!conn)
        return NULL;

    conn->type = type;
    conn->listener = 999;

    if (OV_IO_WEB_CONNECTION == type)
        conn->io_data.callback = io_stream_https;

    SSL *ssl = SSL_new(ctx);

    if (!ssl || (1 != SSL_set_fd(ssl, conn->socket))) {

        if (ssl)
            SSL_free(ssl);

        ov_dict_del(io->connections, (void *)(intptr_t)conn->socket);
        close(*peer);
        return NULL;
    }

    SSL_set_accept_state(ssl);
    conn->tls.ssl = ssl;
    return conn;
}

/*----------------------------------------------------------------------------*/

/* The OpenSSL peer of a connection of the io */
typedef struct tls_peer {

    SSL_CTX *ctx;
    SSL *ssl;
    int fd;
    bool is_server;

    // of a failed handshake
    int error;
    int reason;

} tls_peer;

/*----------------------------------------------------------------------------*/

static void peer_free(tls_peer *peer) {

    if (peer->ssl)
        SSL_free(peer->ssl);

    if (peer->ctx)
        SSL_CTX_free(peer->ctx);

    if (-1 != peer->fd)
        close(peer->fd);

    *peer = (tls_peer){.fd = -1};
    return;
}

/*----------------------------------------------------------------------------*/

/* A client which verifies the certificate of the server with ca, if given */
static bool client_peer(tls_peer *peer, int fd, const char *ca,
                        const char *sni) {

    *peer = (tls_peer){.fd = fd};

    peer->ctx = SSL_CTX_new(TLS_client_method());
    if (!peer->ctx)
        return false;

    if (ca) {

        if (1 != SSL_CTX_load_verify_locations(peer->ctx, ca, NULL))
            return false;

        SSL_CTX_set_verify(peer->ctx, SSL_VERIFY_PEER, NULL);
    }

    peer->ssl = SSL_new(peer->ctx);
    if (!peer->ssl || (1 != SSL_set_fd(peer->ssl, fd)))
        return false;

    SSL_set_connect_state(peer->ssl);

    if (sni && (1 != SSL_set_tlsext_host_name(peer->ssl, sni)))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool server_peer(tls_peer *peer, int fd, const char *cert,
                        const char *key) {

    *peer = (tls_peer){.fd = fd, .is_server = true};

    peer->ctx = SSL_CTX_new(TLS_server_method());
    if (!peer->ctx)
        return false;

    if (1 != SSL_CTX_use_certificate_file(peer->ctx, cert, SSL_FILETYPE_PEM))
        return false;

    if (1 != SSL_CTX_use_PrivateKey_file(peer->ctx, key, SSL_FILETYPE_PEM))
        return false;

    peer->ssl = SSL_new(peer->ctx);
    if (!peer->ssl || (1 != SSL_set_fd(peer->ssl, fd)))
        return false;

    SSL_set_accept_state(peer->ssl);
    return true;
}

/*----------------------------------------------------------------------------*/

/* One step of the handshake of the peer.
 *
 * @returns 1 if it is done, 0 if it goes on, -1 if it failed */
static int peer_handshake_step(tls_peer *peer) {

    ERR_clear_error();

    int r = SSL_do_handshake(peer->ssl);
    if (1 == r)
        return 1;

    int error = SSL_get_error(peer->ssl, r);

    if ((SSL_ERROR_WANT_READ == error) || (SSL_ERROR_WANT_WRITE == error))
        return 0;

    peer->error = error;
    peer->reason = ERR_GET_REASON(ERR_peek_error());
    ERR_clear_error();
    return -1;
}

/*----------------------------------------------------------------------------*/

/* The handshake of the peer and of the connection of the io at socket,
 * step by step in turn.
 *
 * @returns true if the handshake of the peer was done. The connection of
 * the io is done with its handshake as well then, or closed. */
static bool handshake(ov_io *io, int socket, tls_peer *peer) {

    int state = 0;

    for (size_t i = 0; i < 50; i++) {

        if (0 == state)
            state = peer_handshake_step(peer);

        Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
        if (!conn)
            break;

        if ((1 == state) && conn->tls.handshaked)
            break;

        if (!tls_event(socket, OV_EVENT_IO_IN, io))
            break;

        // (it was told about the failure with the event above)
        if (-1 == state)
            break;
    }

    return 1 == state;
}

/*----------------------------------------------------------------------------*/

static int peer_read(tls_peer *peer, void *buffer, int size) {

    int r = -1;

    for (size_t i = 0; i < 3; i++) {

        ERR_clear_error();
        r = SSL_read(peer->ssl, buffer, size);

        if (r > 0)
            return r;

        if (SSL_ERROR_WANT_READ != SSL_get_error(peer->ssl, r))
            break;
    }

    return r;
}

/*----------------------------------------------------------------------------*/

/* true if the certificate the peer got is the one of the file */
static bool peer_got_certificate(tls_peer *peer, const char *path) {

    bool result = false;

    X509 *expected = NULL;
    X509 *cert = SSL_get1_peer_certificate(peer->ssl);

    FILE *fp = fopen(path, "r");

    if (fp) {
        expected = PEM_read_X509(fp, NULL, NULL, NULL);
        fclose(fp);
    }

    if (cert && expected)
        result = (0 == X509_cmp(cert, expected));

    if (cert)
        X509_free(cert);
    if (expected)
        X509_free(expected);

    return result;
}

/*----------------------------------------------------------------------------*/

static bool socket_closed(int socket) {

    char buf[16] = {0};
    return 0 == recv(socket, buf, sizeof(buf), MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

/* true if the peer of the socket closed, what it sent before is dropped */
static bool socket_closed_after_data(int socket) {

    char buf[4096] = {0};

    for (size_t i = 0; i < 100; i++) {

        ssize_t bytes = recv(socket, buf, sizeof(buf), MSG_DONTWAIT);

        if (0 == bytes)
            return true;

        if (bytes < 0)
            return false;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool wait_readable(int socket) {

    struct pollfd pfd = {.fd = socket, .events = POLLIN};
    return 1 == poll(&pfd, 1, 2000);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_parse_sni_extension(void) {

    /* (ov_io_test.c: a valid name, a truncated one, the wrong name type
     * and an empty name) */

    const uint8_t *host = NULL;
    size_t length = 0;

    const uint8_t one[] = {0x00, 0x04, 0x00, 0x00, 0x01, 'a'};

    testrun(!parse_sni_extension(NULL, sizeof(one), &host, &length));
    testrun(!parse_sni_extension(one, sizeof(one), NULL, &length));
    testrun(!parse_sni_extension(one, sizeof(one), &host, NULL));
    testrun(!parse_sni_extension(one, 0, &host, &length));
    testrun(NULL == host);
    testrun(0 == length);

    // the shortest name
    testrun(parse_sni_extension(one, sizeof(one), &host, &length));
    testrun(host == one + 5);
    testrun(1 == length);

    // a list which is longer or shorter than the extension
    const uint8_t longer[] = {0x00, 0x05, 0x00, 0x00, 0x01, 'a'};
    const uint8_t shorter[] = {0x00, 0x03, 0x00, 0x00, 0x01, 'a'};
    host = NULL;
    testrun(!parse_sni_extension(longer, sizeof(longer), &host, &length));
    testrun(!parse_sni_extension(shorter, sizeof(shorter), &host, &length));

    // a list of less than a name
    const uint8_t tiny[] = {0x00, 0x02, 0x00, 0x00, 0x01, 'a'};
    testrun(!parse_sni_extension(tiny, sizeof(tiny), &host, &length));

    // a name which is longer than the list
    const uint8_t overflow[] = {0x00, 0x04, 0x00, 0x00, 0x02, 'a'};
    const uint8_t huge[] = {0x00, 0x04, 0x00, 0xff, 0xff, 'a'};
    testrun(!parse_sni_extension(overflow, sizeof(overflow), &host, &length));
    testrun(!parse_sni_extension(huge, sizeof(huge), &host, &length));
    testrun(NULL == host);

    // trailing bytes / second entry in ServerNameList are rejected
    const uint8_t two[] = {0x00, 0x09, 0x00, 0x00, 0x02, 'a',
                           'b',  0x00, 0x00, 0x01, 'c'};
    host = NULL;
    length = 0;
    testrun(!parse_sni_extension(two, sizeof(two), &host, &length));
    testrun(NULL == host);

    const uint8_t trailing[] = {0x00, 0x05, 0x00, 0x00, 0x01, 'a', 'b'};
    testrun(!parse_sni_extension(trailing, sizeof(trailing), &host, &length));

    // control characters, whitespace, non-ASCII, and path separators rejected
    const uint8_t bad_chars[] = {0x01, 0x1f, ' ', 0x7f, 0x80, '/', '\\'};
    for (size_t i = 0; i < sizeof(bad_chars); i++) {
        uint8_t bad[] = {0x00, 0x06, 0x00, 0x00, 0x03, 'a', bad_chars[i], 'b'};
        testrun(!parse_sni_extension(bad, sizeof(bad), &host, &length));
    }

    // a name of 256 bytes: the length has two bytes
    uint8_t big[5 + 256] = {0x01, 0x03, 0x00, 0x01, 0x00};
    memset(big + 5, 'x', 256);
    testrun(parse_sni_extension(big, sizeof(big), &host, &length));
    testrun(host == big + 5);
    testrun(256 == length);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_io_ssl_config ssl_config(const char *domain, const char *cert,
                                   const char *key, const char *ca) {

    ov_io_ssl_config config = {0};

    if (domain)
        strncpy(config.domain, domain, PATH_MAX - 1);
    if (cert)
        strncpy(config.certificate.cert, cert, PATH_MAX - 1);
    if (key)
        strncpy(config.certificate.key, key, PATH_MAX - 1);
    if (ca)
        strncpy(config.ca.file, ca, PATH_MAX - 1);

    return config;
}

/*----------------------------------------------------------------------------*/

int test_load_certificate(void) {

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);

    ov_io_ssl_config config = ssl_config(DOMAIN_ONE, cert_one, key_one, NULL);

    testrun(!load_certificate(NULL, &config));
    testrun(!load_certificate(ctx, NULL));

    testrun(load_certificate(ctx, &config));
    testrun(NULL != SSL_CTX_get0_certificate(ctx));
    testrun(1 == SSL_CTX_check_private_key(ctx));

    struct {

        const char *cert;
        const char *key;

    } invalid[] = {
        {file_missing, key_one},  {file_garbage, key_one},
        {"", key_one},            {cert_one, file_missing},
        {cert_one, file_garbage}, {cert_one, ""},
        {cert_one, key_two},      {cert_one, cert_one},
        {key_one, key_one},       {test_dir, key_one},
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        SSL_CTX *fresh = SSL_CTX_new(TLS_server_method());
        testrun(fresh);

        config = ssl_config(DOMAIN_ONE, invalid[i].cert, invalid[i].key, NULL);
        testrun(!load_certificate(fresh, &config));

        SSL_CTX_free(fresh);
        ERR_clear_error();
    }

    SSL_CTX_free(ctx);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_load_verify_locations(void) {

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);

    ov_io_ssl_config config = ssl_config(NULL, NULL, NULL, cert_one);

    testrun(!load_verify_locations(NULL, &config));
    testrun(!load_verify_locations(ctx, NULL));

    // (1) a CA file (for our own chain) without client_ca: no client is
    //     asked for a certificate

    testrun(0 == config.verify_depth);
    testrun(load_verify_locations(ctx, &config));
    testrun(4 == config.verify_depth);
    testrun(SSL_VERIFY_NONE == SSL_CTX_get_verify_mode(ctx));
    testrun(SSL_MODE_AUTO_RETRY & SSL_CTX_get_mode(ctx));
    testrun(0 >= sk_X509_NAME_num(SSL_CTX_get_client_CA_list(ctx)));
    SSL_CTX_free(ctx);

    // (2) a directory of CAs

    ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    config = ssl_config(NULL, NULL, NULL, NULL);
    strncpy(config.ca.path, test_dir, PATH_MAX - 1);
    config.verify_depth = 4;

    testrun(load_verify_locations(ctx, &config));
    testrun(4 == config.verify_depth);
    testrun(SSL_VERIFY_NONE == SSL_CTX_get_verify_mode(ctx));
    SSL_CTX_free(ctx);

    // (3) without CA nothing is to be verified with: refused

    ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    config = ssl_config(NULL, NULL, NULL, NULL);

    testrun(!load_verify_locations(ctx, &config));
    testrun(SSL_VERIFY_NONE == SSL_CTX_get_verify_mode(ctx));

    // the CA of the clients is enough
    SSL_CTX *clients = SSL_CTX_new(TLS_server_method());
    testrun(clients);
    strncpy(config.ca.client_ca, cert_two, PATH_MAX - 1);
    testrun(load_verify_locations(clients, &config));
    testrun((SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT) ==
            SSL_CTX_get_verify_mode(clients));
    SSL_CTX_free(clients);

    // (4) a CA file which is none

    config = ssl_config(NULL, NULL, NULL, file_missing);
    testrun(!load_verify_locations(ctx, &config));
    ERR_clear_error();

    config = ssl_config(NULL, NULL, NULL, file_garbage);
    testrun(!load_verify_locations(ctx, &config));
    ERR_clear_error();

    testrun(SSL_VERIFY_NONE == SSL_CTX_get_verify_mode(ctx));
    SSL_CTX_free(ctx);

    // (5) a CA for the clients: each client MUST have a certificate

    ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    config = ssl_config(NULL, NULL, NULL, cert_one);
    strncpy(config.ca.client_ca, cert_two, PATH_MAX - 1);
    config.verify_depth = 3;

    testrun(load_verify_locations(ctx, &config));
    testrun((SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT) ==
            SSL_CTX_get_verify_mode(ctx));
    testrun(3 == SSL_CTX_get_verify_depth(ctx));
    testrun(1 == sk_X509_NAME_num(SSL_CTX_get_client_CA_list(ctx)));

    char name[200] = {0};
    X509_NAME_oneline(sk_X509_NAME_value(SSL_CTX_get_client_CA_list(ctx), 0),
                      name, sizeof(name));
    testrun(NULL != strstr(name, DOMAIN_TWO));
    SSL_CTX_free(ctx);

    // (6) a CA for the clients which is none

    ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    config = ssl_config(NULL, NULL, NULL, cert_one);
    strncpy(config.ca.client_ca, file_missing, PATH_MAX - 1);

    testrun(!load_verify_locations(ctx, &config));
    testrun(0 == (SSL_VERIFY_FAIL_IF_NO_PEER_CERT & SSL_CTX_get_verify_mode(ctx)));
    ERR_clear_error();
    SSL_CTX_free(ctx);

    // (7) explicit no_client_cert: SSL_VERIFY_NONE without CA, refused with client_ca

    ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    config = ssl_config(NULL, NULL, NULL, NULL);
    config.no_client_cert = true;

    testrun(load_verify_locations(ctx, &config));
    testrun(SSL_VERIFY_NONE == SSL_CTX_get_verify_mode(ctx));
    testrun(SSL_MODE_AUTO_RETRY & SSL_CTX_get_mode(ctx));

    strncpy(config.ca.client_ca, cert_two, PATH_MAX - 1);
    testrun(!load_verify_locations(ctx, &config));
    SSL_CTX_free(ctx);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Connect to a listener context within memory, with a client certificate and
 * the session of a former connection if there is one.
 * @returns the session to be used next, NULL if the connection failed */
static SSL_SESSION *g_next_session = NULL;

static int keep_session(SSL *ssl, SSL_SESSION *session) {

    (void)ssl;
    SSL_SESSION_free(g_next_session);
    g_next_session = session;
    return 1;
}

static bool connect_in_memory(SSL_CTX *server_ctx, SSL_CTX *client_ctx,
                              SSL_SESSION *session, bool *resumed) {

    SSL *server = SSL_new(server_ctx);
    SSL *client = SSL_new(client_ctx);
    BIO *one = NULL;
    BIO *two = NULL;

    if (!server || !client || (1 != BIO_new_bio_pair(&one, 0, &two, 0)))
        return false;

    SSL_set_bio(server, one, one);
    SSL_set_bio(client, two, two);
    SSL_set_accept_state(server);
    SSL_set_connect_state(client);
    if (session) SSL_set_session(client, session);

    int s = 0;
    int c = 0;

    for (size_t i = 0; (i < 20) && ((1 != s) || (1 != c)); i++) {
        c = SSL_do_handshake(client);
        s = SSL_do_handshake(server);
    }

    // the tickets follow the handshake
    char byte = 'x';
    bool ok = (1 == s) && (1 == c) && (1 == SSL_write(server, &byte, 1)) &&
              (1 == SSL_read(client, &byte, 1));

    *resumed = SSL_session_reused(server);
    SSL_shutdown(client);
    SSL_free(client);
    SSL_free(server);
    ERR_clear_error();
    return ok;
}

/* Non-mTLS listeners resume sessions; mTLS (client_ca) listeners disable
 * session tickets so static unrotated ticket keys cannot bypass mTLS/PFS. */
int test_listener_resumes_sessions(void) {

    record data = {0};
    ov_event_loop *loop = NULL;
    int peer = -1;
    (void)data;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    // (1) non-mTLS listener resumes sessions via tickets
    Connection *conn = plain_connection(io, NULL, &peer);
    testrun(conn);
    conn->type = OV_IO_LISTENER;
    conn->config.socket.type = TLS;
    conn->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    testrun(open_listener_ctx(io, conn));

    // the name the client asks for is not of interest here
    SSL_CTX_set_client_hello_cb(conn->tls.ctx, NULL, NULL);

    SSL_CTX *client = SSL_CTX_new(TLS_client_method());
    testrun(client);
    SSL_CTX_set_session_cache_mode(client, SSL_SESS_CACHE_CLIENT);
    SSL_CTX_sess_set_new_cb(client, keep_session);

    bool resumed = true;
    testrun(connect_in_memory(conn->tls.ctx, client, NULL, &resumed));
    testrun(!resumed);
    testrun(g_next_session);

    SSL_SESSION *session = g_next_session;
    g_next_session = NULL;
    testrun(connect_in_memory(conn->tls.ctx, client, session, &resumed));
    testrun(resumed);

    SSL_SESSION_free(session);
    SSL_SESSION_free(g_next_session);
    g_next_session = NULL;
    SSL_CTX_free(client);

    testrun(ov_io_close(io, conn->socket));
    close(peer);

    // (2) mTLS listener (client_ca) disables session tickets
    conn = plain_connection(io, NULL, &peer);
    testrun(conn);
    conn->type = OV_IO_LISTENER;
    conn->config.socket.type = TLS;
    conn->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    strncpy(conn->config.ssl.ca.client_ca, cert_two, PATH_MAX - 1);
    testrun(open_listener_ctx(io, conn));
    testrun(0 != (SSL_CTX_get_options(conn->tls.ctx) & SSL_OP_NO_TICKET));
#if OPENSSL_VERSION_NUMBER >= 0x10101000L
    testrun(0 == SSL_CTX_get_num_tickets(conn->tls.ctx));
#endif

    SSL_CTX_set_client_hello_cb(conn->tls.ctx, NULL, NULL);

    client = SSL_CTX_new(TLS_client_method());
    testrun(client);
    testrun(1 == SSL_CTX_use_certificate_file(client, cert_two,
                                              SSL_FILETYPE_PEM));
    testrun(1 ==
            SSL_CTX_use_PrivateKey_file(client, key_two, SSL_FILETYPE_PEM));
    SSL_CTX_set_session_cache_mode(client, SSL_SESS_CACHE_CLIENT);
    SSL_CTX_sess_set_new_cb(client, keep_session);

    resumed = true;
    testrun(connect_in_memory(conn->tls.ctx, client, NULL, &resumed));
    testrun(!resumed);
    testrun(NULL == g_next_session);

    SSL_CTX_free(client);

    testrun(ov_io_close(io, conn->socket));
    close(peer);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_open_listener_ctx(void) {

    record data = {0};
    ov_event_loop *loop = NULL;
    int peer = -1;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    Connection *conn = plain_connection(io, NULL, &peer);
    testrun(conn);
    conn->type = OV_IO_LISTENER;

    // (1) no context of its own: no TLS, or TLS with the domains of the io

    conn->config.socket.type = TCP;
    conn->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    testrun(open_listener_ctx(io, conn));
    testrun(NULL == conn->tls.ctx);

    conn->config.socket.type = TLS;
    conn->config.ssl = (ov_io_ssl_config){0};
    testrun(open_listener_ctx(io, conn));
    testrun(NULL == conn->tls.ctx);

    // SNI TLS listener without cert must fail closed if per-listener TLS
    // options are configured
    conn->config.ssl = ssl_config(DOMAIN_ONE, NULL, key_one, NULL);
    testrun(!open_listener_ctx(io, conn));
    testrun(NULL == conn->tls.ctx);

    conn->config.ssl = ssl_config(DOMAIN_ONE, NULL, NULL, cert_one);
    testrun(!open_listener_ctx(io, conn));
    testrun(NULL == conn->tls.ctx);

    conn->config.ssl = (ov_io_ssl_config){0};
    strncpy(conn->config.ssl.ca.path, test_dir, PATH_MAX - 1);
    testrun(!open_listener_ctx(io, conn));

    conn->config.ssl = (ov_io_ssl_config){0};
    strncpy(conn->config.ssl.ca.client_ca, cert_two, PATH_MAX - 1);
    testrun(!open_listener_ctx(io, conn));

    conn->config.ssl = (ov_io_ssl_config){.no_client_cert = true};
    testrun(!open_listener_ctx(io, conn));

    conn->config.ssl = (ov_io_ssl_config){.verify_depth = 2};
    testrun(!open_listener_ctx(io, conn));

    conn->config.ssl = (ov_io_ssl_config){.allow_tls12 = true};
    testrun(!open_listener_ctx(io, conn));

    conn->config.ssl = (ov_io_ssl_config){.pqc = OV_PQC_POLICY_STRICT};
    testrun(!open_listener_ctx(io, conn));

    conn->config.ssl = (ov_io_ssl_config){.pqc = OV_PQC_POLICY_CLASSICAL};
    testrun(!open_listener_ctx(io, conn));

    // (2) a certificate which cannot be used

    struct {

        const char *cert;
        const char *key;
        const char *ca;

    } invalid[] = {
        {file_missing, key_one, cert_one}, {file_garbage, key_one, cert_one},
        {cert_one, file_missing, cert_one}, {cert_one, "", cert_one},
        {cert_one, key_two, cert_one},      {cert_one, key_one, NULL},
        {cert_one, key_one, file_missing},  {cert_one, key_one, file_garbage},
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        conn->config.ssl = ssl_config(DOMAIN_ONE, invalid[i].cert,
                                      invalid[i].key, invalid[i].ca);

        testrun(!open_listener_ctx(io, conn));
        testrun(NULL == conn->tls.ctx);
        ERR_clear_error();
    }

    // (3) a context for the certificate, TLS 1.3 only, with the domain

    conn->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    testrun(open_listener_ctx(io, conn));
    testrun(conn->tls.ctx);
    testrun(-1 != g_ctx_domain_index);
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(conn->tls.ctx));
    testrun(TLS1_3_VERSION == SSL_CTX_get_max_proto_version(conn->tls.ctx));
    testrun(1 == SSL_CTX_check_private_key(conn->tls.ctx));
    testrun(SSL_VERIFY_NONE == SSL_CTX_get_verify_mode(conn->tls.ctx));
    testrun(4 == conn->config.ssl.verify_depth);

    const char *domain = SSL_CTX_get_ex_data(conn->tls.ctx, g_ctx_domain_index);
    testrun(domain);
    testrun(0 == strcmp(DOMAIN_ONE, domain));
    testrun(domain != conn->config.ssl.domain);

    // freed with the connection (leak checkers)
    testrun(ov_io_close(io, conn->socket));
    close(peer);

    // (4) without domain: an empty one

    conn = plain_connection(io, NULL, &peer);
    testrun(conn);
    conn->config.socket.type = TLS;
    conn->config.ssl = ssl_config(NULL, cert_one, key_one, cert_one);

    testrun(open_listener_ctx(io, conn));
    testrun(conn->tls.ctx);
    domain = SSL_CTX_get_ex_data(conn->tls.ctx, g_ctx_domain_index);
    testrun(domain);
    testrun(0 == domain[0]);

    testrun(ov_io_close(io, conn->socket));
    close(peer);

    // (5) a listener whose context fails is not opened

    ov_io_socket_config config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"}),
        .callbacks = record_callbacks(&data),
        .ssl = ssl_config(DOMAIN_ONE, cert_one, key_two, cert_one)};

    testrun(-1 == ov_io_open_listener(io, config));
    testrun(0 == ov_dict_count(io->connections));
    ERR_clear_error();

    // (the port is free again)
    config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    int listener = ov_io_open_listener(io, config);
    testrun(-1 != listener);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)listener);
    testrun(conn);
    testrun(conn->tls.ctx);
    testrun(accept_tls == conn->io_data.callback);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_load_domains(void) {

    ov_event_loop *loop = NULL;

    // (1) the domains of a directory, one of them the default

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);
    testrun(2 == io->domain.size);
    testrun(io->domain.array);
    testrun((0 == io->domain.default_domain) || (1 == io->domain.default_domain));

    ov_domain *domain = &io->domain.array[io->domain.default_domain];
    testrun(domain->config.is_default);
    testrun(strlen(DOMAIN_TWO) == domain->config.name.length);
    testrun(0 == memcmp(DOMAIN_TWO, domain->config.name.start,
                        domain->config.name.length));

    for (size_t i = 0; i < io->domain.size; i++)
        testrun(NULL != io->domain.array[i].context.tls);

    testrun(ov_io_get_domain(io, DOMAIN_ONE));
    testrun(!ov_io_get_domain(io, DOMAIN_ONE)->config.is_default);

    // tls_init_context: arguments
    ov_domain none = {0};
    testrun(!tls_init_context(NULL, domain));
    testrun(!tls_init_context(io, NULL));
    testrun(!tls_init_context(io, &none));
    testrun(tls_init_context(io, domain));

    // the callback of the contexts: no io, no name
    int alert = 0;
    testrun(SSL_CLIENT_HELLO_ERROR ==
            tls_client_hello_callback(NULL, &alert, NULL));
    testrun(SSL_AD_UNRECOGNIZED_NAME == alert);
    testrun(SSL_CLIENT_HELLO_ERROR ==
            tls_client_hello_callback(NULL, NULL, NULL));

    uint64_t no_io = 0;
    alert = 0;
    testrun(SSL_CLIENT_HELLO_ERROR ==
            tls_client_hello_callback(NULL, &alert, &no_io));
    testrun(SSL_AD_UNRECOGNIZED_NAME == alert);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    // (2) two default domains

    io = io_open(&loop, dir_two_defaults);
    testrun(NULL == io);
    testrun(NULL == ov_event_loop_free(loop));

    // (3) a domain whose key is not the one of its certificate

    io = io_open(&loop, dir_wrong_key);
    testrun(NULL == io);
    testrun(NULL == ov_event_loop_free(loop));
    ERR_clear_error();

    // (4) no domain configs at all

    io = io_open(&loop, file_missing);
    testrun(NULL == io);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_sni_domain_selection(void) {

    /* The certificate of the domain the client asks for is used, the one
     * of the default domain if it asks for none. A client which asks for
     * a domain which is not there is refused. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);
    testrun(2 == io->domain.size);

    SSL_CTX *any = io->domain.array[0].context.tls;

    struct {

        const char *sni;
        const char *domain; // NULL: refused
        const char *ca;

    } cases[] = {
        {DOMAIN_ONE, DOMAIN_ONE, cert_one},
        {DOMAIN_TWO, DOMAIN_TWO, cert_two},
        {"ONE.TEST", DOMAIN_ONE, cert_one},
        {"Two.Test", DOMAIN_TWO, cert_two},

        // no name: the default domain
        {NULL, DOMAIN_TWO, cert_two},

        // not a domain, or more or less than the name of one
        {"three.test", NULL, NULL},
        {"one.tes", NULL, NULL},
        {"one.test.org", NULL, NULL},
        {"ne.test", NULL, NULL},
        {"x", NULL, NULL},
    };

    int closed = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        int fd = -1;
        tls_peer client = {.fd = -1};

        Connection *conn =
            server_connection(io, &data, any, OV_IO_CONNECTION, &fd);
        testrun(conn);
        int socket = conn->socket;

        testrun(client_peer(&client, fd, cases[i].ca, cases[i].sni));

        if (cases[i].domain) {

            testrun(handshake(io, socket, &client));
            testrun(X509_V_OK == SSL_get_verify_result(client.ssl));
            testrun(peer_got_certificate(&client, cases[i].ca));

            testrun(conn == ov_dict_get(io->connections,
                                        (void *)(intptr_t)socket));
            testrun(conn->tls.handshaked);
            testrun(conn->established);
            testrun((NULL != cases[i].sni) == conn->tls.sni_present);
            testrun(0 == strcasecmp(cases[i].domain, conn->domain));
            testrun(0 == strcmp("TLSv1.3", SSL_get_version(conn->tls.ssl)));
            testrun(closed == data.closed);

            // the domain is given to the callback with the data
            testrun(4 == SSL_write(client.ssl, "data", 4));
            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            testrun((int)i + 1 == data.io_calls);
            testrun(0 == strcmp("data", data.data));
            testrun(0 == strcasecmp(cases[i].domain, data.domain));

            testrun(ov_io_close(io, socket));
            closed++;

        } else {

            testrun(!handshake(io, socket, &client));
            testrun(SSL_ERROR_SSL == client.error);
            testrun(SSL_R_TLSV1_UNRECOGNIZED_NAME == client.reason);

            // closed by the io
            testrun(!has_connection(io, socket));
            closed++;
            testrun(socket_closed_after_data(fd));
        }

        testrun(closed == data.closed);
        peer_free(&client);
    }

    // a HTTPS connection has to send its first request in addition

    int fd = -1;
    tls_peer client = {.fd = -1};

    Connection *conn = server_connection(io, &data, any, OV_IO_WEB_CONNECTION, &fd);
    testrun(conn);
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, conn->socket, &client));
    testrun(conn->tls.handshaked);
    testrun(!conn->established);
    testrun(0 == strcmp(DOMAIN_ONE, conn->domain));
    testrun(ov_io_close(io, conn->socket));
    peer_free(&client);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    // without default domain: the first one

    io = io_open(&loop, NULL);
    testrun(io);
    testrun(ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                NULL, NULL));
    testrun(ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, test_dir,
                                NULL, NULL));
    testrun(-1 == io->domain.default_domain);

    // (started with the context of the other one)
    conn = server_connection(io, &data, io->domain.array[1].context.tls,
                             OV_IO_CONNECTION, &fd);
    testrun(conn);
    testrun(client_peer(&client, fd, cert_two, NULL));
    testrun(handshake(io, conn->socket, &client));
    testrun(X509_V_OK == SSL_get_verify_result(client.ssl));
    testrun(peer_got_certificate(&client, cert_two));
    testrun(!conn->tls.sni_present);
    testrun(0 == strcmp(DOMAIN_TWO, conn->domain));
    peer_free(&client);

    // the policy is the one of the domain, not of the context started with
    if (ov_pqc_is_supported()) {

        SSL_CTX *two = io->domain.array[0].context.tls;
        SSL_CTX *one = io->domain.array[1].context.tls;

        testrun(ov_pqc_configure_tls_ctx_with_policy(one,
                                                     OV_PQC_POLICY_STRICT));
        io->domain.array[1].config.pqc = OV_PQC_POLICY_STRICT;

        struct {
            SSL_CTX *start;
            const char *sni;
            const char *ca;
            bool ok;
        } with[] = {{one, DOMAIN_ONE, cert_one, false},
                    {two, DOMAIN_ONE, cert_one, false},
                    {two, DOMAIN_TWO, cert_two, true},
                    {one, DOMAIN_TWO, cert_two, true}};

        for (size_t i = 0; i < sizeof(with) / sizeof(with[0]); i++) {

            conn = server_connection(io, &data, with[i].start,
                                     OV_IO_CONNECTION, &fd);
            testrun(conn);
            testrun(client_peer(&client, fd, with[i].ca, with[i].sni));
            testrun(1 == SSL_set1_groups_list(client.ssl, "X25519"));
            testrun(with[i].ok == handshake(io, conn->socket, &client));
            peer_free(&client);
        }
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_sni_listener_certificate(void) {

    /* A listener with a certificate of its own serves its domain, and
     * clients which ask for no name. (ov_io_test.c: the name, and a name
     * its name starts with) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    int listener_peer = -1;
    Connection *listener = plain_connection(io, NULL, &listener_peer);
    testrun(listener);
    listener->type = OV_IO_LISTENER;
    listener->config.socket.type = TLS;
    listener->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    testrun(open_listener_ctx(io, listener));
    testrun(listener->tls.ctx);

    struct {

        const char *sni;
        bool accepted;

    } cases[] = {
        {DOMAIN_ONE, true},      {"ONE.test", true},        {NULL, true},
        {DOMAIN_TWO, false},     {"one.test.org", false},   {"one.tes", false},
        {"xne.test", false},
    };

    int closed = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        int fd = -1;
        tls_peer client = {.fd = -1};

        Connection *conn = server_connection(io, &data, listener->tls.ctx,
                                             OV_IO_CONNECTION, &fd);
        testrun(conn);
        int socket = conn->socket;

        testrun(client_peer(&client, fd, cert_one, cases[i].sni));

        if (cases[i].accepted) {

            testrun(handshake(io, socket, &client));
            testrun(X509_V_OK == SSL_get_verify_result(client.ssl));
            testrun(conn->tls.handshaked);
            testrun((NULL != cases[i].sni) == conn->tls.sni_present);

            // SNI is normalized to lowercase; an io without domains knows no
            // domain for a client without name unless conn->config.ssl is set
            if (cases[i].sni)
                testrun(0 == strcmp(DOMAIN_ONE, conn->domain));
            else
                testrun(0 == strcmp("unknown", conn->domain));

            testrun(ov_io_close(io, socket));

        } else {

            testrun(!handshake(io, socket, &client));
            testrun(SSL_ERROR_SSL == client.error);
            testrun(SSL_R_TLSV1_UNRECOGNIZED_NAME == client.reason);
            testrun(!has_connection(io, socket));
        }

        closed++;
        testrun(closed == data.closed);
        peer_free(&client);
    }

    /* The listener is closed before the client of an accepted connection
     * says hello: its domain is kept with the context */

    int fd = -1;
    tls_peer client = {.fd = -1};

    Connection *conn = server_connection(io, &data, listener->tls.ctx,
                                         OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;

    testrun(ov_io_close(io, listener->socket));
    close(listener_peer);

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    testrun(conn->tls.handshaked);
    testrun(ov_io_close(io, socket));
    peer_free(&client);

    conn = NULL;

    // a listener without domain: for clients without name only

    listener = plain_connection(io, NULL, &listener_peer);
    testrun(listener);
    listener->type = OV_IO_LISTENER;
    listener->config.socket.type = TLS;
    listener->config.ssl = ssl_config(NULL, cert_one, key_one, cert_one);
    testrun(open_listener_ctx(io, listener));

    conn = server_connection(io, &data, listener->tls.ctx, OV_IO_CONNECTION,
                             &fd);
    testrun(conn);
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(!handshake(io, conn->socket, &client));
    testrun(SSL_R_TLSV1_UNRECOGNIZED_NAME == client.reason);
    peer_free(&client);

    conn = server_connection(io, &data, listener->tls.ctx, OV_IO_CONNECTION,
                             &fd);
    testrun(conn);
    testrun(client_peer(&client, fd, cert_one, NULL));
    testrun(handshake(io, conn->socket, &client));
    testrun(conn->tls.handshaked);
    peer_free(&client);

    close(listener_peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_update_certificate(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    int listener_peer = -1;
    Connection *listener = plain_connection(io, NULL, &listener_peer);
    testrun(listener);
    const int socket = listener->socket;

    ov_io_ssl_config one = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    ov_io_ssl_config two = ssl_config(DOMAIN_TWO, cert_two, key_two, cert_two);

    // no listener, or one without a certificate of its own
    testrun(!ov_io_update_certificate(io, socket, &two));
    listener->type = OV_IO_LISTENER;
    testrun(!ov_io_update_certificate(io, socket, &two));

    listener->config.socket.type = TLS;
    listener->config.ssl = one;
    testrun(open_listener_ctx(io, listener));

    testrun(!ov_io_update_certificate(NULL, socket, &two));
    testrun(!ov_io_update_certificate(io, -1, &two));
    testrun(!ov_io_update_certificate(io, socket, NULL));

    // accepted before: goes on with the former certificate
    int fd = -1;
    tls_peer client = {.fd = -1};
    Connection *conn = server_connection(io, &data, listener->tls.ctx,
                                         OV_IO_CONNECTION, &fd);
    testrun(conn);

    // one which cannot be used: nothing changes
    SSL_CTX *former = listener->tls.ctx;
    ov_io_ssl_config wrong = ssl_config(DOMAIN_TWO, cert_two, key_one, cert_two);
    testrun(!ov_io_update_certificate(io, socket, &wrong));
    testrun(former == listener->tls.ctx);
    testrun(0 == strcmp(DOMAIN_ONE, listener->config.ssl.domain));

    testrun(ov_io_update_certificate(io, socket, &two));
    testrun(former != listener->tls.ctx);
    testrun(0 == strcmp(DOMAIN_TWO, listener->config.ssl.domain));

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, conn->socket, &client));
    testrun(X509_V_OK == SSL_get_verify_result(client.ssl));
    testrun(0 == ov_io_get_send_queue(io, conn->socket));
    testrun(ov_io_close(io, conn->socket));
    peer_free(&client);

    // the next one gets the new one
    conn = server_connection(io, &data, listener->tls.ctx, OV_IO_CONNECTION,
                             &fd);
    testrun(conn);
    testrun(client_peer(&client, fd, cert_two, DOMAIN_TWO));
    testrun(handshake(io, conn->socket, &client));
    testrun(X509_V_OK == SSL_get_verify_result(client.ssl));

    // what waits for a peer which does not read
    testrun(0 == ov_io_get_send_queue(NULL, conn->socket));
    testrun(0 == ov_io_get_send_queue(io, -1));
    conn->io_data.out.bytes = 42;
    testrun(42 == ov_io_get_send_queue(io, conn->socket));
    conn->io_data.out.bytes = 0;

    testrun(ov_io_close(io, conn->socket));
    peer_free(&client);
    close(listener_peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handshake_states(void) {

    /* The handshake of an accepted connection */

    record data = {0};
    ov_event_loop *loop = NULL;
    uint64_t no_io = 0;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    Connection *conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;

    testrun(!tls_event(socket, OV_EVENT_IO_IN, NULL));
    testrun(!tls_event(socket, OV_EVENT_IO_IN, &no_io));
    testrun(!tls_event(socket + 1000, OV_EVENT_IO_IN, io));
    testrun(!io_stream_ssl(socket + 1000, OV_EVENT_IO_IN, io));
    testrun(!io_stream_https(socket + 1000, OV_EVENT_IO_IN, io));

    // (1) nothing of the client yet: to be tried again

    bool want_write = false;
    testrun(OV_IO_HANDSHAKE_AGAIN ==
            tls_perform_handshake(io, conn, &want_write));
    testrun(!want_write);
    testrun(conn->tls.ssl);
    testrun(!conn->tls.handshaked);

    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(has_connection(io, socket));
    testrun(!conn->tls.handshaked);
    testrun(!conn->established);
    testrun(conn->io_data.registered);
    testrun(!conn->io_data.out_enabled);
    testrun(0 == data.io_calls);

    // (2) a part of the hello: the same

    testrun(5 == send(fd, "\x16\x03\x01\x02\x00", 5, 0));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(!conn->tls.handshaked);
    testrun(!conn->established);
    testrun(conn->tls.ssl);
    testrun(0 == data.closed);

    // (3) the peer closes within the handshake

    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    testrun(socket_closed(fd));
    close(fd);

    // (4) closed without a handshake

    const uint8_t closing_events[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_ERR,
                                      OV_EVENT_IO_CLOSE | OV_EVENT_IO_OUT};

    for (size_t i = 0; i < sizeof(closing_events); i++) {

        conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        socket = conn->socket;

        testrun(tls_event(socket, closing_events[i], io));
        testrun(!has_connection(io, socket));
        testrun(2 + (int)i == data.closed);
        close(fd);
    }

    // a connection which is closing does no handshake
    tls_peer client = {.fd = -1};

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, NULL, DOMAIN_ONE));
    testrun(0 == peer_handshake_step(&client));

    conn->closing = true;
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(5 == data.closed);
    peer_free(&client);

    // (5) no TLS: failed, there is no TLS to shut down

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;

    testrun(18 == send(fd, "GET / HTTP/1.0\r\n\r\n", 18, 0));

    testrun(OV_IO_HANDSHAKE_FAILED ==
            tls_perform_handshake(io, conn, &want_write));
    testrun(NULL == conn->tls.ssl);
    testrun(!conn->tls.handshaked);

    // the connection is not closed by the handshake, but by its caller
    testrun(has_connection(io, socket));
    testrun(5 == data.closed);

    // nothing is done with it any more
    testrun(!tls_handshake(io, conn));
    testrun(!tls_flush(io, conn));

    uint8_t buffer[100] = {0};
    size_t bytes = 0;
    testrun(-1 == tls_read(conn, buffer, sizeof(buffer), &bytes));
    testrun(has_connection(io, socket));

    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(6 == data.closed);
    close(fd);

    // (6) the peer is gone

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    close(fd);

    testrun(OV_IO_HANDSHAKE_FAILED ==
            tls_perform_handshake(io, conn, &want_write));
    testrun(!conn->tls.handshaked);
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(7 == data.closed);

    // (7) step by step

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));

    // the hello of the client, answered by the io
    testrun(0 == peer_handshake_step(&client));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(!conn->tls.handshaked);
    testrun(!conn->established);
    testrun(0 == conn->domain[0]);

    // done for the client, which is not yet for the io
    testrun(1 == peer_handshake_step(&client));
    testrun(!conn->tls.handshaked);

    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(conn->tls.handshaked);
    testrun(conn->established);
    testrun(conn->tls.sni_present);
    testrun(0 == strcmp(DOMAIN_ONE, conn->domain));
    testrun(!conn->io_data.out_enabled);
    testrun(0 == data.io_calls);
    testrun(7 == data.closed);

    peer_free(&client);

    testrun(NULL == ov_io_free(io));
    testrun(8 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tls_io(void) {

    /* Data of a connection whose handshake is done */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};
    char in[100] = {0};

    Connection *conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;

    // (1) sent before the handshake is done: sent with its end

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = (uint8_t *)"early", .length = 5}));
    testrun(out_pending(conn));
    testrun(5 == conn->io_data.out.bytes);
    testrun(-1 == recv(fd, in, sizeof(in), MSG_DONTWAIT | MSG_PEEK));

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    testrun(conn->tls.handshaked);

    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);
    testrun(!conn->io_data.out_enabled);

    testrun(5 == peer_read(&client, in, sizeof(in)));
    testrun(0 == memcmp("early", in, 5));

    // (2) nothing to read, nothing to send

    uint8_t buffer[100] = {0};
    size_t bytes = 0;

    testrun(0 == tls_read(conn, buffer, sizeof(buffer), &bytes));
    testrun(0 == bytes);
    testrun(tls_flush(io, conn));
    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_OUT, io));
    testrun(0 == data.io_calls);
    testrun(has_connection(io, socket));

    // (3) data of the peer

    testrun(5 == SSL_write(client.ssl, "hello", 5));
    testrun(1 == tls_read(conn, buffer, sizeof(buffer), &bytes));
    testrun(5 == bytes);
    testrun(0 == memcmp("hello", buffer, 5));

    testrun(5 == SSL_write(client.ssl, "world", 5));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(1 == data.io_calls);
    testrun(socket == data.socket);
    testrun(0 == strcmp("world", data.data));
    testrun(0 == strcmp(DOMAIN_ONE, data.domain));

    // (4) a read which had to wait until TLS is able to write

    testrun(5 == SSL_write(client.ssl, "again", 5));

    conn->tls.read_wants_write = true;
    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(2 == data.io_calls);
    testrun(0 == strcmp("again", data.data));
    testrun(!conn->tls.read_wants_write);

    // without it nothing is read for a writable socket
    testrun(4 == SSL_write(client.ssl, "wait", 4));
    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(2 == data.io_calls);
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(3 == data.io_calls);
    testrun(0 == strcmp("wait", data.data));

    // (5) data for the peer, an empty buffer is no data

    ov_buffer *empty = ov_buffer_create(10);
    testrun(empty);
    testrun(0 == empty->length);
    testrun(ov_list_queue_push(conn->io_data.out.queue, empty));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = (uint8_t *)"reply", .length = 5}));
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);
    testrun(5 == peer_read(&client, in, sizeof(in)));
    testrun(0 == memcmp("reply", in, 5));

    /* (6) the peer does not read: what TLS does not take waits, and is
     * sent in order when the socket is writable again */

    const size_t total = 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    for (size_t i = 0; i < total; i++)
        message[i] = (uint8_t)(i % 251);

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));
    testrun(conn->io_data.out_enabled);
    testrun(conn->io_data.out.bytes > 0);
    testrun(conn->io_data.out.bytes <= total);

    size_t got = 0;

    for (size_t i = 0; (i < 100000) && (got < total); i++) {

        int r = SSL_read(client.ssl, received + got, (int)(total - got));

        if (r > 0) {
            got += (size_t)r;
            continue;
        }

        testrun(SSL_ERROR_WANT_READ == SSL_get_error(client.ssl, r));
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
        testrun(has_connection(io, socket));
    }

    testrun(got == total);
    testrun(0 == memcmp(message, received, total));

    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);
    testrun(!conn->io_data.out_enabled);
    testrun(3 == data.io_calls);

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    // (7) the peer shuts TLS down: closed

    testrun(0 == SSL_shutdown(client.ssl));
    testrun(-1 == tls_read(conn, buffer, sizeof(buffer), &bytes));
    testrun(conn->tls.ssl);
    testrun(has_connection(io, socket));
    testrun(0 == data.closed);

    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    testrun(3 == data.io_calls);
    peer_free(&client);

    // (8) the peer is gone without it: closed

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(4 == SSL_write(client.ssl, "last", 4));
    peer_free(&client);

    // what it sent before is read first
    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(4 == data.io_calls);
    testrun(0 == strcmp("last", data.data));
    testrun(!has_connection(io, socket));
    testrun(2 == data.closed);

    // (9) what is no TLS within the connection: no TLS is left, closed

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    uint8_t record_of_nothing[5 + 32] = {0x17, 0x03, 0x03, 0x00, 0x20};
    testrun((ssize_t)sizeof(record_of_nothing) ==
            send(fd, record_of_nothing, sizeof(record_of_nothing), 0));

    testrun(-1 == tls_read(conn, buffer, sizeof(buffer), &bytes));
    testrun(NULL == conn->tls.ssl);
    testrun(has_connection(io, socket));

    testrun(!tls_flush(io, conn));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(3 == data.closed);
    testrun(4 == data.io_calls);
    peer_free(&client);

    // (10) the peer is gone when something is sent: closed by the event loop

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    peer_free(&client);

    testrun(!io_send(io, conn,
                     (ov_memory_pointer){.start = (uint8_t *)"nobody",
                                         .length = 6}));
    testrun(conn->closing);
    testrun(has_connection(io, socket));
    testrun(3 == data.closed);

    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(4 == data.closed);

    testrun(NULL == ov_io_free(io));
    testrun(4 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_input(void) {

    /* A connection which is closed once its output is sent
     * (close_after_flush): input of the peer during the flush is taken from
     * the socket, but neither delivered nor counted as activity. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};
    char in[100] = {0};

    const size_t total = 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    for (size_t i = 0; i < total; i++)
        message[i] = (uint8_t)(i % 241);

    // (1) input during the flush, closed when all is sent

    Connection *conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    testrun(conn->tls.handshaked);

    // the peer does not read: output is left
    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));

    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(conn->last_update_usec > 1);
    testrun(has_connection(io, socket));
    testrun(0 == data.closed);

    // the start of the flush, as far as the timeout is concerned
    conn->last_update_usec = 1;

    // nothing is sent any more
    size_t queued = conn->io_data.out.bytes;
    testrun(!io_send(io, conn,
                     (ov_memory_pointer){.start = (uint8_t *)"late",
                                         .length = 4}));
    testrun(queued == conn->io_data.out.bytes);

    // one record of more than the 4096 bytes read at once, and a small one
    testrun(6000 == SSL_write(client.ssl, message, 6000));
    testrun(7 == SSL_write(client.ssl, "ignored", 7));
    testrun(recv(socket, in, sizeof(in), MSG_DONTWAIT | MSG_PEEK) > 0);

    // a record of TLS is taken with each event, as the event loop calls
    // for a socket which is readable still

    size_t events_in = 0;

    while (recv(socket, in, sizeof(in), MSG_DONTWAIT | MSG_PEEK) > 0) {

        events_in++;
        testrun(events_in <= 2);

        testrun(tls_event(socket, OV_EVENT_IO_IN, io));

        testrun(has_connection(io, socket));
        testrun(conn->closing);
        testrun(conn->close_after_flush);
        testrun(out_pending(conn));
        testrun(0 == data.io_calls);
        testrun(0 == data.bytes);
        testrun(0 == data.closed);
        testrun(1 == conn->last_update_usec);
    }

    testrun(events_in > 0);

    // taken from the socket and from TLS
    testrun(-1 == recv(socket, in, sizeof(in), MSG_DONTWAIT | MSG_PEEK));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));
    testrun(conn->tls.ssl);
    testrun(0 == SSL_pending(conn->tls.ssl));

    // readable without input, and writable without space: goes on
    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_OUT, io));
    testrun(has_connection(io, socket));
    testrun(1 == conn->last_update_usec);
    testrun(0 == data.io_calls);

    size_t got = 0;
    bool input_sent = false;

    for (size_t i = 0; (i < 100000) && (got < total); i++) {

        int r = SSL_read(client.ssl, received + got, (int)(total - got));

        if (r > 0) {
            got += (size_t)r;
            continue;
        }

        testrun(SSL_ERROR_WANT_READ == SSL_get_error(client.ssl, r));

        // closed already: all of it is on its way
        testrun(has_connection(io, socket));

        if (!input_sent) {
            testrun(4 == SSL_write(client.ssl, "more", 4));
            input_sent = true;
        }

        testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_OUT, io));
        testrun(0 == data.io_calls);
    }

    testrun(input_sent);
    testrun(got == total);
    testrun(0 == memcmp(message, received, total));

    // the last of the output went out: closed
    if (has_connection(io, socket))
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    testrun(0 == data.io_calls);
    testrun(0 == data.bytes);

    // nothing but the message was sent to the peer
    testrun(SSL_read(client.ssl, in, sizeof(in)) <= 0);
    peer_free(&client);

    /* (2) the peer closes TLS during the flush: it is done sending and MAY
     * read still, the flush goes on (see
     * check_close_after_flush_half_close). Closed when it is gone. */

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));
    close_after_flush(io, conn);
    testrun(conn->close_after_flush);

    testrun(0 == SSL_shutdown(client.ssl));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(conn->io_data.in_eof);
    testrun(1 == data.closed);
    peer_free(&client);

    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(2 == data.closed);
    testrun(0 == data.io_calls);

    // (3) what is no TLS during the flush: closed

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));
    close_after_flush(io, conn);

    uint8_t record_of_nothing[5 + 32] = {0x17, 0x03, 0x03, 0x00, 0x20};
    testrun((ssize_t)sizeof(record_of_nothing) ==
            send(fd, record_of_nothing, sizeof(record_of_nothing), 0));

    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(3 == data.closed);
    testrun(0 == data.io_calls);
    peer_free(&client);

    /* (4) close or error of the socket during the flush: closed, the input
     * is not read. (A close with input is the end of the input for some
     * loops, see check_close_after_flush_half_close.) */

    uint8_t events[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_ERR,
                        OV_EVENT_IO_IN | OV_EVENT_IO_ERR};

    for (size_t i = 0; i < sizeof(events); i++) {

        conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        socket = conn->socket;
        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        testrun(io_send(io, conn, (ov_memory_pointer){.start = message,
                                                      .length = total}));
        testrun(out_pending(conn));
        close_after_flush(io, conn);
        testrun(has_connection(io, socket));

        testrun(5 == SSL_write(client.ssl, "input", 5));
        testrun(tls_event(socket, events[i], io));
        testrun(!has_connection(io, socket));
        testrun(4 + (int)i == data.closed);
        testrun(0 == data.io_calls);
        peer_free(&client);
    }

    // (5) nothing left to send: not flushed, closed with the next event,
    // whatever the peer sent

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(!out_pending(conn));
    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(!conn->close_after_flush);
    testrun(has_connection(io, socket));

    testrun(5 == SSL_write(client.ssl, "input", 5));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(7 == data.closed);
    testrun(0 == data.io_calls);
    peer_free(&client);

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    testrun(NULL == ov_io_free(io));
    testrun(7 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The socket takes a part of the output of the tests only, whatever the
 * default of the system is */
static bool small_send_buffer(int socket) {

    int size = 4096;
    return 0 == setsockopt(socket, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
}

/*----------------------------------------------------------------------------*/

static bool timed_out(Connection *conn, uint64_t now) {

    struct container1 container = {
        .now = now, .list = ov_list_create((ov_list_config){0})};

    void *key = (void *)(intptr_t)42;

    bool result = check_connection_timeout(key, conn, &container);

    size_t count = ov_list_count(container.list);
    bool is_key = (key == ov_list_pop(container.list));

    ov_list_free(container.list);

    return result && (1 == count) && is_key;
}

/*----------------------------------------------------------------------------*/

typedef struct responder {

    ov_io *io;
    uint8_t *message;
    size_t size;
    int calls;

} responder;

/*----------------------------------------------------------------------------*/

/* Answers input with output which is sent before the close, as HTTPS does
 * for a request with "Connection: close" */
static bool respond_and_close(void *userdata, int socket, const char *domain,
                              const ov_memory_pointer buffer) {

    UNUSED(domain);
    UNUSED(buffer);

    responder *r = (responder *)userdata;
    r->calls++;

    Connection *conn = ov_dict_get(r->io->connections, (void *)(intptr_t)socket);

    if (conn && io_send(r->io, conn, (ov_memory_pointer){.start = r->message,
                                                         .length = r->size}))
        close_after_flush(r->io, conn);

    return true;
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_half_close(void) {

    /* A peer which is done sending (close of TLS, shutdown of the write
     * side of its socket) reads still. The end of its input closed the
     * connection with output left: a response larger than the socket
     * takes at once was cut off. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const size_t total = 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    for (size_t i = 0; i < total; i++)
        message[i] = (uint8_t)(i % 241);

    // the events of a loop for the end of input: input, or input and close
    uint8_t events[] = {OV_EVENT_IO_IN, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE};

    for (size_t n = 0; n < sizeof(events); n++) {

        Connection *conn =
            server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        int socket = conn->socket;
        testrun(small_send_buffer(socket));

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        testrun(io_send(io, conn, (ov_memory_pointer){.start = message,
                                                      .length = total}));
        testrun(out_pending(conn));

        close_after_flush(io, conn);
        testrun(conn->close_after_flush);
        testrun(!conn->io_data.in_eof);
        testrun(!conn->io_data.in_disabled);

        // the last of its input, and the end of it
        testrun(4 == SSL_write(client.ssl, "tail", 4));
        testrun(0 == SSL_shutdown(client.ssl));
        testrun(0 == shutdown(fd, SHUT_WR));
        testrun(wait_readable(socket));

        for (size_t i = 0; (i < 3) && !conn->io_data.in_eof; i++) {

            testrun(tls_event(socket, events[n], io));
            testrun(has_connection(io, socket));
        }

        // the flush goes on
        testrun(conn->io_data.in_eof);
        testrun(conn->closing);
        testrun(out_pending(conn));
        testrun((int)n == data.closed);
        testrun(0 == data.io_calls);

        // input is not watched any more: the socket is readable forever
        testrun(conn->io_data.registered);
        testrun(conn->io_data.in_disabled);

        // an event for input which was on its way
        testrun(tls_event(socket, OV_EVENT_IO_IN, io));
        testrun(has_connection(io, socket));

        size_t got = 0;
        memset(received, 0, total);

        for (size_t i = 0; (i < 100000) && (got < total); i++) {

            int r = SSL_read(client.ssl, received + got, (int)(total - got));

            if (r > 0) {
                got += (size_t)r;
                continue;
            }

            testrun(SSL_ERROR_WANT_READ == SSL_get_error(client.ssl, r));
            testrun(has_connection(io, socket));
            testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
        }

        // all of it, then closed
        testrun(got == total);
        testrun(0 == memcmp(message, received, total));

        if (has_connection(io, socket))
            testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

        testrun(!has_connection(io, socket));
        testrun((int)n + 1 == data.closed);
        testrun(0 == data.io_calls);
        peer_free(&client);
    }

    /* A request and the end of the input with one event, which is a close
     * for some loops: answered, and the answer is sent */

    responder resp = {.io = io, .message = message, .size = total};

    Connection *conn = server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_and_close};

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(7 == SSL_write(client.ssl, "request", 7));
    testrun(0 == SSL_shutdown(client.ssl));
    testrun(0 == shutdown(fd, SHUT_WR));
    testrun(wait_readable(socket));

    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(1 == resp.calls);
    testrun(has_connection(io, socket));
    testrun(conn->close_after_flush);
    testrun(out_pending(conn));

    for (size_t i = 0; (i < 3) && !conn->io_data.in_eof; i++) {

        testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
        testrun(has_connection(io, socket));
    }

    testrun(conn->io_data.in_eof);
    testrun(conn->io_data.in_disabled);

    size_t got = 0;
    memset(received, 0, total);

    for (size_t i = 0; (i < 100000) && (got < total); i++) {

        int r = SSL_read(client.ssl, received + got, (int)(total - got));

        if (r > 0) {
            got += (size_t)r;
            continue;
        }

        testrun(SSL_ERROR_WANT_READ == SSL_get_error(client.ssl, r));
        testrun(has_connection(io, socket));
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(got == total);
    testrun(0 == memcmp(message, received, total));

    if (has_connection(io, socket))
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

    testrun(!has_connection(io, socket));
    testrun(1 == resp.calls);
    peer_free(&client);

    // ... but not for a peer which is gone

    conn = server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_and_close};

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(7 == SSL_write(client.ssl, "request", 7));
    peer_free(&client);

    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(2 == resp.calls);
    testrun(!has_connection(io, socket));

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_progress(void) {

    /* The time a flush before the close has was counted from its start: a
     * peer which reads, but slowly, was cut off as one which does not
     * read at all. It counts from the last output the socket took. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const size_t total = 2 * 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    Connection *conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->established = true;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));
    close_after_flush(io, conn);

    // a peer which reads a bit from time to time, the last time long ago

    size_t got = 0;

    for (size_t step = 0; step < 20; step++) {

        const uint64_t before = ov_time_get_current_time_usecs();

        conn->last_update_usec = 7;
        testrun(timed_out(conn, before));

        for (size_t i = 0; (i < 200) && (7 == conn->last_update_usec); i++) {

            int r = SSL_read(client.ssl, received, 4096);
            if (r > 0)
                got += (size_t)r;

            testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
            testrun(has_connection(io, socket));
        }

        // output went out: the time starts again
        testrun(conn->last_update_usec >= before);
        testrun(!timed_out(conn, ov_time_get_current_time_usecs()));

        const uint64_t last = conn->last_update_usec;
        testrun(!timed_out(conn, last + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC - 1));
        testrun(timed_out(conn, last + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));
    }

    testrun(out_pending(conn));
    testrun(got < total);

    // it stops reading: the socket takes what fits, then nothing

    for (size_t i = 0; i < 10000; i++) {

        conn->last_update_usec = 11;
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

        if (11 == conn->last_update_usec)
            break;
    }

    // events without output are no activity
    testrun(11 == conn->last_update_usec);
    testrun(4 == SSL_write(client.ssl, "junk", 4));
    testrun(wait_readable(socket));
    testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_OUT, io));
    testrun(has_connection(io, socket));
    testrun(11 == conn->last_update_usec);
    testrun(0 == data.io_calls);

    testrun(!timed_out(conn, 11 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC - 1));
    testrun(timed_out(conn, 11 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));

    // the same for a peer which is done sending
    testrun(0 == SSL_shutdown(client.ssl));
    testrun(wait_readable(socket));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(conn->io_data.in_eof);
    testrun(11 == conn->last_update_usec);
    testrun(timed_out(conn, 11 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));

    // dropped by the check of the io
    testrun(0 == data.closed);
    testrun(run_timeout_check(io->timer.timeouts, io));
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);

    peer_free(&client);

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_tls_output_progress(void) {

    /* Output a slow peer takes from the socket, with writable events, is
     * progress for the stall limit, as for plain TCP: a buffer of several
     * records is taken one part at a time, the queued bytes stay the same
     * until all of it is written. (Any event of a connection which is not
     * closing counts for the idle limit.) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);
    testrun(io->config.limits.idle_timeout_usec > 0);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const size_t total = 2 * 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    Connection *conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->established = true;
    conn->authenticated = true;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));
    testrun(!conn->closing);

    for (size_t step = 0; step < 10; step++) {

        const uint64_t before = ov_time_get_current_time_usecs();

        // stalled since long ago, as far as the io knows
        conn->last_update_usec = 7;
        conn->out_stall_since_usec = 7;
        conn->out_stall_bytes = conn->io_data.out.bytes;

        for (size_t i = 0; (i < 200) && (7 == conn->out_stall_since_usec);
             i++) {

            SSL_read(client.ssl, received, 4096);
            testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
            testrun(has_connection(io, socket));
        }

        testrun(conn->last_update_usec >= before);
        testrun(0 == conn->out_stall_since_usec);
        testrun(!timed_out(conn, ov_time_get_current_time_usecs()));
    }

    testrun(out_pending(conn));

    // it stops reading: the socket takes what fits, then nothing

    for (size_t i = 0; i < 10000; i++) {

        conn->out_stall_since_usec = 11;
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

        if (11 == conn->out_stall_since_usec)
            break;
    }

    // events without output are no progress
    testrun(11 == conn->out_stall_since_usec);
    testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    testrun(11 == conn->out_stall_since_usec);

    peer_free(&client);

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct send_record {

    ov_io *io;
    int io_calls;
    size_t bytes;
    size_t first;
    bool send;
    bool send_results[2];
    uint8_t *message;
    size_t message_size;

} send_record;

/*----------------------------------------------------------------------------*/

/* Sends a message with the first input, and a second one, which is more
 * than a peer which does not read is allowed to leave waiting */
static bool send_at_io(void *userdata, int socket, const char *domain,
                       const ov_memory_pointer buffer) {

    UNUSED(domain);

    send_record *r = (send_record *)userdata;

    r->io_calls++;
    r->bytes += buffer.length;

    if (1 != r->io_calls)
        return true;

    r->first = buffer.length;

    if (!r->send)
        return true;

    r->send_results[0] = ov_io_send(
        r->io, socket,
        (ov_memory_pointer){.start = r->message, .length = r->message_size});

    r->send_results[1] = ov_io_send(
        r->io, socket, (ov_memory_pointer){.start = r->message, .length = 1});

    return true;
}

/*----------------------------------------------------------------------------*/

int check_tls_event_records(void) {

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    const size_t total = 1024 * 1024;
    uint8_t *message = calloc(1, total);
    testrun(message);
    memset(message, 'r', total);

    send_record data = {.io = io, .message = message, .message_size = total};

    // events of what is no connection of the io
    testrun(!tls_event(12345, OV_EVENT_IO_IN, io));
    testrun(!tls_event(12345, OV_EVENT_IO_IN, NULL));
    testrun(!tls_event(12345, OV_EVENT_IO_IN, &data));

    for (size_t i = 0; i < 3; i++) {

        int fd = -1;
        tls_peer client = {.fd = -1};

        Connection *conn =
            server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        int socket = conn->socket;

        // sockets which hold a whole record of TLS
        int size = 256 * 1024;
        testrun(0 == setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)));
        testrun(0 ==
                setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size)));

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        data.io_calls = 0;
        data.bytes = 0;
        data.first = 0;
        data.send_results[0] = false;
        data.send_results[1] = false;

        /* One record of the max size of TLS is more than is read at once:
         * the rest of it is within TLS, where the event loop does not see
         * it */

        testrun(16384 == SSL_write(client.ssl, message, 16384));

        switch (i) {

        case 0:

            // (1) no callback for the data: taken and dropped
            testrun(NULL == conn->config.callbacks.io);
            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            testrun(has_connection(io, socket));
            testrun(0 == SSL_pending(conn->tls.ssl));
            testrun(0 == data.io_calls);
            break;

        case 1:

            // (2) all of the record is delivered with one event
            conn->config.callbacks =
                (ov_io_callback){.userdata = &data, .io = send_at_io};
            data.send = false;

            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            testrun(has_connection(io, socket));
            testrun(2 == data.io_calls);
            testrun(OV_SSL_MAX_BUFFER == data.first);
            testrun(16384 == data.bytes);
            testrun(0 == SSL_pending(conn->tls.ssl));
            testrun(!conn->closing);
            break;

        case 2:

            /* (3) the callback sends more than the peer is allowed to
             * leave waiting: the connection is to be closed, the rest of
             * the record is not delivered any more */

            conn->config.callbacks =
                (ov_io_callback){.userdata = &data, .io = send_at_io};
            data.send = true;
            io->config.limits.max_send_queue_bytes = 1024;

            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            testrun(data.send_results[0]);
            testrun(!data.send_results[1]);
            testrun(has_connection(io, socket));
            testrun(conn->closing);
            testrun(!conn->close_after_flush);
            testrun(1 == data.io_calls);
            testrun(OV_SSL_MAX_BUFFER == data.bytes);
            testrun(16384 - OV_SSL_MAX_BUFFER == SSL_pending(conn->tls.ssl));

            // closed with the next event, without a delivery
            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            testrun(!has_connection(io, socket));
            testrun(1 == data.io_calls);
            break;
        }

        if (has_connection(io, socket))
            testrun(ov_io_close(io, socket));

        peer_free(&client);
    }

    message = ov_data_pointer_free(message);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_sni_and_domain_arguments(void) {

    const uint8_t *host = NULL;
    size_t length = 0;

    // a name without content
    const uint8_t empty[] = {0x00, 0x03, 0x00, 0x00, 0x00};
    testrun(!parse_sni_extension(empty, sizeof(empty), &host, &length));

    // a name with a zero within: it would end there as a string
    const uint8_t zero[] = {0x00, 0x06, 0x00, 0x00, 0x03, 'a', 0x00, 'b'};
    testrun(!parse_sni_extension(zero, sizeof(zero), &host, &length));
    const uint8_t zero_end[] = {0x00, 0x05, 0x00, 0x00, 0x02, 'a', 0x00};
    testrun(!parse_sni_extension(zero_end, sizeof(zero_end), &host, &length));

    // some other type of name
    const uint8_t type[] = {0x00, 0x04, 0x01, 0x00, 0x01, 'a'};
    testrun(!parse_sni_extension(type, sizeof(type), &host, &length));
    testrun(NULL == host);
    testrun(0 == length);

    /* arguments of a domain which are longer than a path */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, NULL);
    testrun(io);
    testrun(0 == io->domain.size);

    char too_long[PATH_MAX + 1] = {0};
    memset(too_long, 'x', PATH_MAX);

    testrun(!ov_io_enable_domain(NULL, DOMAIN_TWO, cert_two, key_two, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, NULL, cert_two, key_two, test_dir, NULL,
                                 NULL));
    testrun(!ov_io_enable_domain(io, "", cert_two, key_two, test_dir, NULL,
                                 NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, NULL, key_two, test_dir, NULL,
                                 NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, NULL, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, too_long, cert_two, key_two, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, too_long, key_two, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, too_long, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, too_long,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                 too_long, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                 NULL, too_long));

    // an authority which is not there
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                 "/nothing/ca.pem", NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                 NULL, "/nothing/ca"));

    // a key of some other certificate
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_one, test_dir,
                                 NULL, NULL));
    ERR_clear_error();

    testrun(0 == io->domain.size);
    testrun(NULL == ov_io_get_domain(io, DOMAIN_TWO));

    // with an authority
    testrun(ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                cert_one, test_dir));
    testrun(1 == io->domain.size);

    ov_domain *domain = ov_io_get_domain(io, DOMAIN_TWO);
    testrun(domain);
    testrun(domain->context.tls);
    testrun(0 == strcmp(test_dir, domain->config.path));
    testrun(0 == strcmp(cert_one, domain->config.certificate.ca.file));
    testrun(0 == strcmp(test_dir, domain->config.certificate.ca.path));
    testrun(0 == strcmp(cert_two, domain->config.certificate.cert));
    testrun(0 == strcmp(key_two, domain->config.certificate.key));

    // once only
    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                 NULL, NULL));
    testrun(1 == io->domain.size);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int connect_client(ov_socket_configuration config, int listener) {

    int client = ov_socket_create(config, true, NULL);

    if (-1 == client)
        return -1;

    if (!wait_readable(listener)) {
        close(client);
        return -1;
    }

    return client;
}

/*----------------------------------------------------------------------------*/

int test_accept_tls(void) {

    /* The handlers of the listeners are called by the test, once a client
     * waits to be accepted */

    record data = {0};
    ov_event_loop *loop = NULL;
    uint64_t no_io = 0;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    // (1) a listener with the domains of the io

    ov_io_socket_config config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"}),
        .callbacks = record_callbacks(&data)};

    int listener = ov_io_open_listener(io, config);
    testrun(-1 != listener);

    Connection *listener_conn =
        ov_dict_get(io->connections, (void *)(intptr_t)listener);
    testrun(listener_conn);
    testrun(NULL == listener_conn->tls.ctx);

    testrun(!accept_tls(listener, OV_EVENT_IO_IN, NULL));
    testrun(!accept_tls(listener, OV_EVENT_IO_IN, &no_io));
    testrun(!accept_tls(listener + 1000, OV_EVENT_IO_IN, io));
    testrun(!accept_tls(listener, OV_EVENT_IO_OUT, io));
    testrun(!accept_https(listener + 1000, OV_EVENT_IO_IN, io));

    // nobody to accept
    testrun(!accept_tls(listener, OV_EVENT_IO_IN, io));
    testrun(1 == ov_dict_count(io->connections));

    int client = connect_client(config.socket, listener);
    testrun(-1 != client);

    testrun(accept_tls(listener, OV_EVENT_IO_IN, io));
    testrun(1 == data.accepted);
    testrun(2 == ov_dict_count(io->connections));

    Connection *conn =
        ov_dict_get(io->connections, (void *)(intptr_t)data.socket);
    testrun(conn);
    testrun(OV_IO_CONNECTION == conn->type);
    testrun(listener == conn->listener);
    testrun(io_stream_ssl == conn->io_data.callback);
    testrun(is_tls(conn));
    testrun(conn->io_data.registered);
    testrun(conn->counted_ip);
    testrun(!conn->established);
    testrun(!conn->tls.handshaked);
    testrun(NULL == conn->tls.ctx);
    testrun(conn->tls.ssl);
    testrun(SSL_is_server(conn->tls.ssl));
    testrun(conn->socket == SSL_get_fd(conn->tls.ssl));

    // started with the default domain, whatever the client asks for
    testrun(io->domain.array[io->domain.default_domain].context.tls ==
            SSL_get_SSL_CTX(conn->tls.ssl));
    testrun(0 == (SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER &
                  SSL_get_mode(conn->tls.ssl)));

    // (2) a listener with a certificate of its own

    ov_io_socket_config own = config;
    own.socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"});
    own.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);

    int own_listener = ov_io_open_listener(io, own);
    testrun(-1 != own_listener);

    listener_conn = ov_dict_get(io->connections, (void *)(intptr_t)own_listener);
    testrun(listener_conn);
    testrun(listener_conn->tls.ctx);

    int own_client = connect_client(own.socket, own_listener);
    testrun(-1 != own_client);
    testrun(accept_tls(own_listener, OV_EVENT_IO_IN, io));
    testrun(2 == data.accepted);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)data.socket);
    testrun(conn);
    testrun(own_listener == conn->listener);
    testrun(conn->tls.ssl);
    testrun(listener_conn->tls.ctx == SSL_get_SSL_CTX(conn->tls.ssl));

    // the context of the listener is not the one of its connections
    testrun(NULL == conn->tls.ctx);

    // (3) HTTPS

    ov_io_https_config https = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"}),
        .callbacks.userdata = &data,
        .allow_missing_origin = false};

    int https_listener = ov_io_open_https(io, https);
    testrun(-1 != https_listener);

    listener_conn =
        ov_dict_get(io->connections, (void *)(intptr_t)https_listener);
    testrun(listener_conn);
    testrun(accept_https == listener_conn->io_data.callback);

    int https_client = connect_client(https.socket, https_listener);
    testrun(-1 != https_client);

    int before = (int)ov_dict_count(io->connections);
    testrun(accept_https(https_listener, OV_EVENT_IO_IN, io));
    testrun(before + 1 == (int)ov_dict_count(io->connections));

    // (no accept callback: the new connection is the one of the listener)
    conn = NULL;

    for (int fd = 0; fd < 100; fd++) {

        Connection *c = ov_dict_get(io->connections, (void *)(intptr_t)fd);

        if (c && (https_listener == c->listener))
            conn = c;
    }

    testrun(conn);
    testrun(OV_IO_WEB_CONNECTION == conn->type);
    testrun(io_stream_https == conn->io_data.callback);
    testrun(is_tls(conn));
    testrun(&data == conn->https.callbacks.userdata);
    testrun(!conn->https.allow_missing_origin);
    testrun(conn->tls.ssl);
    testrun(!conn->tls.handshaked);
    testrun(SSL_is_server(conn->tls.ssl));
    testrun(SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER & SSL_get_mode(conn->tls.ssl));

    // (4) a listener is closed by an event, with its connections

    testrun(6 == ov_dict_count(io->connections));
    testrun(accept_tls(listener, OV_EVENT_IO_CLOSE, io));
    testrun(4 == ov_dict_count(io->connections));
    testrun(!has_connection(io, listener));
    testrun(2 == data.closed);

    testrun(accept_https(https_listener, OV_EVENT_IO_ERR, io));
    testrun(2 == ov_dict_count(io->connections));
    testrun(!has_connection(io, https_listener));
    testrun(has_connection(io, own_listener));

    close(client);
    close(own_client);
    close(https_client);

    testrun(NULL == ov_io_free(io));
    testrun(4 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_io_socket_config client_config(record *data, const char *host,
                                         const char *domain, const char *ca) {

    ov_io_socket_config config = {.callbacks = record_callbacks(data),
                                  .ssl = ssl_config(domain, NULL, NULL, ca)};

    config.socket.type = TLS;
    config.socket.port = 12345;

    if (host)
        strncpy(config.socket.host, host, sizeof(config.socket.host) - 1);

    return config;
}

/*----------------------------------------------------------------------------*/

/* true if both are the same IP address, however it is written */
static bool same_address(const char *a, const char *b) {

    for (size_t i = 0; i < 2; i++) {

        int family = (0 == i) ? AF_INET : AF_INET6;

        uint8_t addr_a[sizeof(struct in6_addr)] = {0};
        uint8_t addr_b[sizeof(struct in6_addr)] = {0};

        if ((1 == inet_pton(family, a, addr_a)) &&
            (1 == inet_pton(family, b, addr_b)))
            return 0 == memcmp(addr_a, addr_b, sizeof(addr_a));
    }

    return false;
}

/*----------------------------------------------------------------------------*/

int test_init_ssl_client(void) {

    /* The TLS setup of an outgoing connection, which is given a connected
     * socket (register_client_connection) */

    record data = {0};
    ov_event_loop *loop = NULL;
    int sp[2] = {-1, -1};

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    // (1) setups which fail: no connection, the socket is closed

    ov_io_socket_config invalid[8] = {0};

    // nothing to verify the certificate of the server with
    invalid[0] = client_config(&data, "127.0.0.1", DOMAIN_ONE, NULL);
    invalid[1] = client_config(&data, "127.0.0.1", DOMAIN_ONE, file_missing);
    invalid[2] = client_config(&data, "127.0.0.1", DOMAIN_ONE, file_garbage);

    // a certificate of the client which cannot be used
    invalid[3] = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    strncpy(invalid[3].ssl.certificate.cert, file_missing, PATH_MAX - 1);
    strncpy(invalid[3].ssl.certificate.key, key_two, PATH_MAX - 1);

    invalid[4] = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    strncpy(invalid[4].ssl.certificate.cert, cert_two, PATH_MAX - 1);
    strncpy(invalid[4].ssl.certificate.key, file_missing, PATH_MAX - 1);

    invalid[5] = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    strncpy(invalid[5].ssl.certificate.cert, cert_two, PATH_MAX - 1);
    strncpy(invalid[5].ssl.certificate.key, key_one, PATH_MAX - 1);

    invalid[6] = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    strncpy(invalid[6].ssl.certificate.cert, cert_two, PATH_MAX - 1);

    // no name the certificate of the server is to be for
    invalid[7] = client_config(&data, NULL, NULL, cert_one);

    for (size_t i = 0; i < 8; i++) {

        testrun(nonblocking_pair(sp));

        testrun(-1 == register_client_connection(io, sp[0], invalid[i], false));
        testrun(0 == ov_dict_count(io->connections));
        testrun(socket_closed_after_data(sp[1]));
        close(sp[1]);
        ERR_clear_error();

        // never connected for its owner, but closed
        testrun(0 == data.connected);
        testrun((int)i + 1 == data.closed);
    }

    testrun(0 == ov_list_count(io->reconnects.list));

    // tried again, if that is configured
    invalid[0].auto_reconnect = true;
    testrun(nonblocking_pair(sp));
    testrun(-1 == register_client_connection(io, sp[0], invalid[0], false));
    testrun(1 == ov_list_count(io->reconnects.list));
    testrun(9 == data.closed);
    close(sp[1]);

    // (2) a connection which started its handshake

    ov_io_socket_config config =
        client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);

    testrun(nonblocking_pair(sp));
    int socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);
    testrun(1 == data.connected);

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(OV_IO_CLIENT_CONNECTION == conn->type);
    testrun(io_stream_ssl == conn->io_data.callback);
    testrun(is_tls(conn));
    testrun(conn->io_data.registered);
    testrun(!conn->tls.handshaked);
    testrun(!conn->established);
    testrun(conn->tls.ctx);
    testrun(conn->tls.ssl);
    testrun(!SSL_is_server(conn->tls.ssl));
    testrun(socket == SSL_get_fd(conn->tls.ssl));
    testrun(0 == strcmp(DOMAIN_ONE, conn->domain));
    testrun(4 == conn->config.ssl.verify_depth);

    // the handshake goes on with a timer as well
    testrun(OV_TIMER_INVALID != conn->timer_id);

    // TLS 1.3, and the certificate of the server is verified
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(conn->tls.ctx));
    testrun(SSL_VERIFY_PEER == SSL_CTX_get_verify_mode(conn->tls.ctx));
    testrun(SSL_VERIFY_PEER == SSL_get_verify_mode(conn->tls.ssl));
    testrun(4 == SSL_CTX_get_verify_depth(conn->tls.ctx));
    testrun(NULL == SSL_CTX_get0_certificate(conn->tls.ctx));

    // for the domain, which the server is asked for
    X509_VERIFY_PARAM *param = SSL_get0_param(conn->tls.ssl);
    testrun(param);

    const char *name = X509_VERIFY_PARAM_get0_host(param, 0);
    testrun(name);
    testrun(0 == strcmp(DOMAIN_ONE, name));
    testrun(NULL == X509_VERIFY_PARAM_get0_host(param, 1));
    testrun(X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS &
            X509_VERIFY_PARAM_get_hostflags(param));

    name = SSL_get_servername(conn->tls.ssl, TLSEXT_NAMETYPE_host_name);
    testrun(name);
    testrun(0 == strcmp(DOMAIN_ONE, name));

    // its hello is sent
    uint8_t hello[5] = {0};
    testrun(5 == recv(sp[1], hello, sizeof(hello), MSG_DONTWAIT | MSG_PEEK));
    testrun(0x16 == hello[0]);

    testrun(ov_io_close(io, socket));
    testrun(10 == data.closed);
    close(sp[1]);

    // (3) with a certificate of its own, and with TLS 1.2 allowed

    config = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    strncpy(config.ssl.certificate.cert, cert_two, PATH_MAX - 1);
    strncpy(config.ssl.certificate.key, key_two, PATH_MAX - 1);
    config.ssl.allow_tls12 = true;
    config.ssl.verify_depth = 5;

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(TLS1_2_VERSION == SSL_CTX_get_min_proto_version(conn->tls.ctx));
    testrun(5 == SSL_CTX_get_verify_depth(conn->tls.ctx));
    testrun(NULL != SSL_CTX_get0_certificate(conn->tls.ctx));
    testrun(1 == SSL_CTX_check_private_key(conn->tls.ctx));

    testrun(ov_io_close(io, socket));
    close(sp[1]);

    /* (4) without domain the certificate has to be one for the host of
     * the socket: as IP address if it is one, and the server is asked for
     * no name */

    const char *hosts[] = {"127.0.0.1", "2001:db8::1", "host.test"};

    for (size_t i = 0; i < 3; i++) {

        config = client_config(&data, hosts[i], NULL, cert_one);

        testrun(nonblocking_pair(sp));
        socket = register_client_connection(io, sp[0], config, false);
        testrun(sp[0] == socket);

        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
        testrun(conn);
        testrun(0 == conn->domain[0]);
        testrun(NULL ==
                SSL_get_servername(conn->tls.ssl, TLSEXT_NAMETYPE_host_name));

        param = SSL_get0_param(conn->tls.ssl);
        testrun(param);

        char *ip = X509_VERIFY_PARAM_get1_ip_asc(param);
        name = X509_VERIFY_PARAM_get0_host(param, 0);

        if (i < 2) {

            testrun(ip);
            testrun(same_address(hosts[i], ip));
            testrun(NULL == name);

        } else {

            testrun(NULL == ip);
            testrun(name);
            testrun(0 == strcmp(hosts[i], name));
        }

        OPENSSL_free(ip);

        testrun(ov_io_close(io, socket));
        close(sp[1]);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Connect a TLS client of the io to a server with cert, over a socketpair.
 *
 * @returns the socket of the client if its handshake was done, -1 if not
 * (the connection is closed then). The server is to be freed. */
static int client_connects(ov_io *io, ov_io_socket_config config,
                           const char *cert, const char *key,
                           tls_peer *server) {

    int sp[2] = {-1, -1};

    if (!nonblocking_pair(sp))
        return -1;

    if (!server_peer(server, sp[1], cert, key)) {
        close(sp[0]);
        return -1;
    }

    int socket = register_client_connection(io, sp[0], config, false);
    if (-1 == socket)
        return -1;

    bool done = handshake(io, socket, server);

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);

    if (!conn)
        return -1;

    if (!done || !conn->tls.handshaked) {
        ov_io_close(io, socket);
        return -1;
    }

    return socket;
}

/*----------------------------------------------------------------------------*/

int test_client_verifies_peer_name(void) {

    /* (ov_io_test.c: the domain is not the one of the certificate, the
     * IP of the host is not within the certificate, the domain of the
     * certificate) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    struct {

        const char *host;
        const char *domain;
        const char *ca;

        // of the server
        const char *cert;
        const char *key;

        bool connected;

    } cases[] = {

        // the host as name, if no domain is given
        {DOMAIN_ONE, NULL, cert_one, cert_one, key_one, true},
        {"ONE.test", NULL, cert_one, cert_one, key_one, true},
        {DOMAIN_TWO, NULL, cert_one, cert_one, key_one, false},
        {"sub." DOMAIN_ONE, NULL, cert_one, cert_one, key_one, false},

        // the domain, not the host
        {DOMAIN_TWO, DOMAIN_ONE, cert_one, cert_one, key_one, true},
        {DOMAIN_ONE, DOMAIN_TWO, cert_one, cert_one, key_one, false},

        // a certificate for the name, but not of the CA
        {DOMAIN_ONE, NULL, cert_two, cert_one, key_one, false},

        // an IP address has to be within the certificate as IP address
        {"127.0.0.1", NULL, cert_ip, cert_ip, key_ip, true},
        {"127.0.0.2", NULL, cert_ip, cert_ip, key_ip, false},
        {"::1", NULL, cert_ip, cert_ip, key_ip, false},
        {"127.0.0.1", NULL, cert_ip_as_name, cert_ip_as_name, key_ip_as_name,
         false},

        // and is no name of a domain
        {"127.0.0.1", "127.0.0.1", cert_ip_as_name, cert_ip_as_name,
         key_ip_as_name, false},

        // the domain is used, also when the host is an IP address
        {"127.0.0.1", DOMAIN_ONE, cert_one, cert_one, key_one, true},
        {"127.0.0.1", DOMAIN_ONE, cert_ip, cert_ip, key_ip, false},

        // wildcards for a whole label only
        {"127.0.0.1", "a.sub.test", cert_wildcard, cert_wildcard, key_wildcard,
         true},
        {"127.0.0.1", "sub.test", cert_wildcard, cert_wildcard, key_wildcard,
         false},
        {"127.0.0.1", "a.b.sub.test", cert_wildcard, cert_wildcard,
         key_wildcard, false},
        {"127.0.0.1", DOMAIN_ONE, cert_partial, cert_partial, key_partial,
         false},
    };

    int closed = 0;
    int received = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        tls_peer server = {.fd = -1};

        ov_io_socket_config config =
            client_config(&data, cases[i].host, cases[i].domain, cases[i].ca);

        int socket =
            client_connects(io, config, cases[i].cert, cases[i].key, &server);

        testrun((int)i + 1 == data.connected);

        if (cases[i].connected) {

            testrun(-1 != socket);

            Connection *conn =
                ov_dict_get(io->connections, (void *)(intptr_t)socket);
            testrun(conn);
            testrun(conn->tls.handshaked);
            testrun(conn->established);
            testrun(OV_TIMER_INVALID == conn->timer_id);
            testrun(X509_V_OK == SSL_get_verify_result(conn->tls.ssl));
            testrun(closed == data.closed);

            // the server was asked for the domain, if there is one
            const char *name =
                SSL_get_servername(server.ssl, TLSEXT_NAMETYPE_host_name);

            if (cases[i].domain) {
                testrun(name);
                testrun(0 == strcmp(cases[i].domain, name));
            } else {
                testrun(NULL == name);
            }

            // data in both directions
            char in[16] = {0};

            testrun(ov_io_send(io, socket,
                               (ov_memory_pointer){.start = (uint8_t *)"ping",
                                                   .length = 4}));
            testrun(4 == peer_read(&server, in, sizeof(in)));
            testrun(0 == memcmp("ping", in, 4));

            testrun(4 == SSL_write(server.ssl, "pong", 4));
            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            received++;
            testrun(received == data.io_calls);
            testrun(0 == strcmp("pong", data.data));
            testrun(0 == strcmp(cases[i].domain ? cases[i].domain : "",
                                data.domain));

            testrun(ov_io_close(io, socket));

        } else {

            testrun(-1 == socket);
            testrun(received == data.io_calls);
        }

        closed++;
        testrun(closed == data.closed);
        testrun(0 == ov_dict_count(io->connections));

        peer_free(&server);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_client_handshake_states(void) {

    /* The handshake of an outgoing connection */

    record data = {0};
    ov_event_loop *loop = NULL;
    int sp[2] = {-1, -1};
    bool want_write = false;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    // (1) nothing to do a handshake with

    Connection none = {.io = io, .socket = -1, .timer_id = OV_TIMER_INVALID};
    testrun(OV_IO_HANDSHAKE_FAILED ==
            tls_perform_client_handshake(&none, &want_write));
    testrun(OV_TIMER_INVALID == none.timer_id);

    ov_io_socket_config config =
        client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);

    testrun(nonblocking_pair(sp));
    int socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);

    int fd = conn->socket;
    conn->socket = -1;
    testrun(OV_IO_HANDSHAKE_FAILED ==
            tls_perform_client_handshake(conn, &want_write));
    conn->socket = fd;

    // (2) nothing of the server yet: to be tried again, the timer is set

    uint32_t timer = conn->timer_id;
    testrun(OV_TIMER_INVALID != timer);

    testrun(OV_IO_HANDSHAKE_AGAIN ==
            tls_perform_client_handshake(conn, &want_write));
    testrun(!want_write);
    testrun(!conn->tls.handshaked);
    testrun(OV_TIMER_INVALID != conn->timer_id);

    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(!conn->tls.handshaked);
    testrun(!conn->established);
    testrun(OV_TIMER_INVALID != conn->timer_id);

    /* (3) the handshake goes on with the timer: the callback of the timer
     * is called by the test */

    tls_peer server = {.fd = -1};
    testrun(server_peer(&server, sp[1], cert_one, key_one));

    // the hello of the client, answered by the server
    testrun(0 == peer_handshake_step(&server));

    timer = conn->timer_id;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    testrun(perform_client_handshake_triggered(timer, conn));

    testrun(has_connection(io, socket));
    testrun(conn->tls.handshaked);
    testrun(conn->established);
    testrun(OV_TIMER_INVALID == conn->timer_id);
    testrun(X509_V_OK == SSL_get_verify_result(conn->tls.ssl));
    testrun(0 == data.closed);

    testrun(1 == peer_handshake_step(&server));

    testrun(ov_io_close(io, socket));
    testrun(1 == data.closed);
    peer_free(&server);

    // (4) the timer of a connection which is closing closes it

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);

    timer = conn->timer_id;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));

    conn->closing = true;
    testrun(perform_client_handshake_triggered(timer, conn));
    testrun(!has_connection(io, socket));
    testrun(2 == data.closed);
    testrun(socket_closed_after_data(sp[1]));
    close(sp[1]);

    // (5) and so does the timer of a handshake which fails: no TLS

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);

    testrun(19 == send(sp[1], "HTTP/1.0 200 OK\r\n\r\n", 19, 0));

    timer = conn->timer_id;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    testrun(perform_client_handshake_triggered(timer, conn));
    testrun(!has_connection(io, socket));
    testrun(3 == data.closed);
    close(sp[1]);
    ERR_clear_error();

    // (6) the server is gone within the handshake

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);
    testrun(has_connection(io, socket));

    close(sp[1]);
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(4 == data.closed);
    ERR_clear_error();

    // (7) closed by an event without input

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);

    testrun(has_connection(io, socket));
    testrun(tls_event(socket, OV_EVENT_IO_CLOSE, io));
    testrun(!has_connection(io, socket));
    testrun(5 == data.closed);
    close(sp[1]);

    testrun(5 == data.connected);

    testrun(NULL == ov_io_free(io));
    testrun(5 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void ignore_event(void *userdata, int socket, ov_value *msg) {

    UNUSED(userdata);
    UNUSED(socket);
    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

int test_enable_domain(void) {

    /* (ov_io_test.c: no io, no name, no certificate file, a domain
     * enabled twice, the certificates of three domains) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    char long_name[PATH_MAX + 1] = {0};
    memset(long_name, 'a', PATH_MAX);

    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, NULL, key_one, test_dir, NULL,
                                 NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, NULL, test_dir, NULL,
                                 NULL));
    testrun(!ov_io_enable_domain(io, "", cert_one, key_one, test_dir, NULL,
                                 NULL));
    testrun(!ov_io_enable_domain(io, long_name, cert_one, key_one, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, long_name, key_one, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, long_name, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, long_name,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, test_dir,
                                 long_name, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, test_dir,
                                 NULL, long_name));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, file_missing,
                                 test_dir, NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one,
                                 file_missing, NULL, NULL));

    // a certificate and a key which are none, or not of each other
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, file_garbage, key_one,
                                 test_dir, NULL, NULL));
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_two, test_dir,
                                 NULL, NULL));
    ERR_clear_error();

    testrun(0 == io->domain.size);
    testrun(NULL == ov_io_get_domain(io, DOMAIN_ONE));

    testrun(ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, test_dir,
                                cert_one, test_dir));
    testrun(1 == io->domain.size);

    ov_domain *domain = ov_io_get_domain(io, DOMAIN_ONE);
    testrun(domain);
    testrun(domain->context.tls);
    testrun(!domain->config.is_default);
    testrun(0 == strcmp(cert_one, domain->config.certificate.cert));
    testrun(0 == strcmp(key_one, domain->config.certificate.key));
    testrun(0 == strcmp(cert_one, domain->config.certificate.ca.file));
    testrun(0 == strcmp(test_dir, domain->config.certificate.ca.path));
    testrun(0 == strcmp(test_dir, domain->config.path));
    testrun(-1 == io->domain.default_domain);

    // the name of a domain in any case is the domain
    testrun(!ov_io_enable_domain(io, "ONE.TEST", cert_one, key_one, test_dir,
                                 NULL, NULL));
    testrun(1 == io->domain.size);

    /* What is registered at a domain is kept when another one is enabled,
     * and when one is not */

    testrun(ov_io_enable_websocket_events(io, DOMAIN_ONE, "/events", &data,
                                          ignore_event));

    SSL_CTX *ctx = domain->context.tls;

    testrun(!ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_one, test_dir,
                                 NULL, NULL));
    ERR_clear_error();
    testrun(1 == io->domain.size);
    testrun(domain == ov_io_get_domain(io, DOMAIN_ONE));

    testrun(ov_io_enable_domain(io, DOMAIN_TWO, cert_two, key_two, test_dir,
                                NULL, NULL));
    testrun(2 == io->domain.size);

    domain = ov_io_get_domain(io, DOMAIN_ONE);
    testrun(domain);
    testrun(ctx == domain->context.tls);
    testrun(domain->event_handler.uri);
    testrun(NULL != ov_dict_get(domain->event_handler.uri, "/events"));

    domain = ov_io_get_domain(io, DOMAIN_TWO);
    testrun(domain);
    testrun(domain->context.tls);
    testrun(ctx != domain->context.tls);
    testrun(NULL == domain->event_handler.uri);

    // both are served, starting with the context of either one

    const char *names[] = {DOMAIN_ONE, DOMAIN_TWO};
    const char *cas[] = {cert_one, cert_two};

    for (size_t i = 0; i < 2; i++) {

        int fd = -1;
        tls_peer client = {.fd = -1};

        Connection *conn =
            server_connection(io, &data, io->domain.array[1 - i].context.tls,
                              OV_IO_CONNECTION, &fd);
        testrun(conn);
        testrun(client_peer(&client, fd, cas[i], names[i]));
        testrun(handshake(io, conn->socket, &client));
        testrun(X509_V_OK == SSL_get_verify_result(client.ssl));
        testrun(peer_got_certificate(&client, cas[i]));
        testrun(0 == strcmp(names[i], conn->domain));
        peer_free(&client);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool write_test_file(const char *name, const uint8_t *content,
                            size_t size) {

    char path[PATH_MAX] = {0};
    if (!test_file(path, test_dir, name))
        return false;

    FILE *fp = fopen(path, "wb");
    if (!fp)
        return false;

    bool ok = (1 == fwrite(content, size, 1, fp));
    return (0 == fclose(fp)) && ok;
}

/*----------------------------------------------------------------------------*/

/* Send count requests for a file at once, read nothing, then read all.
 *
 * @param half_close the client is done sending behind its requests
 * @returns 1, or -1 (testrun): as a bool a failure was true */
static int pipelined_requests(const char *name, const uint8_t *content,
                              size_t size, size_t count, bool half_close) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    // less than the files: an answer MAY wait only if none is before it
    io->config.limits.max_send_queue_bytes = 1000;

    int fd = -1;
    tls_peer client = {.fd = -1};

    Connection *conn =
        server_connection(io, &data, io->domain.array[0].context.tls,
                          OV_IO_WEB_CONNECTION, &fd);
    testrun(conn);
    const int socket = conn->socket;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    testrun(set_events(io, conn, false));

    char request[200] = {0};
    const int request_size =
        snprintf(request, sizeof(request),
                 "GET /%s HTTP/1.1\r\nHost: " DOMAIN_ONE "\r\n\r\n", name);

    /* in one go: records of TLS which hold more than is read at once, and
     * a part of them left in TLS */

    const size_t requests_size = count * (size_t)request_size;
    char *requests = calloc(1, requests_size + 1);
    testrun(requests);
    for (size_t i = 0; i < count; i++)
        memcpy(requests + i * (size_t)request_size, request,
               (size_t)request_size);

    size_t sent = 0;

    for (size_t i = 0; (i < 1000) && (sent < requests_size); i++) {

        size_t len = requests_size - sent;
        if (len > 16384)
            len = 16384;

        int bytes = SSL_write(client.ssl, requests + sent, (int)len);
        if (bytes > 0)
            sent += (size_t)bytes;

        loop->run(loop, 1000);

        // (the rest is taken once the client reads)
        if ((bytes <= 0) && (i > 100))
            break;
    }

    const bool all_sent = (sent == requests_size);
    testrun(all_sent);

    if (half_close) {
        SSL_shutdown(client.ssl);
        testrun(0 == shutdown(fd, SHUT_WR));
    }

    // (1) the client does not read: one answer is kept, not one per request

    loop->run(loop, 50 * 1000);

    testrun(has_connection(io, socket));
    testrun(out_pending(conn));
    testrun(conn->io_data.in_paused);
    testrun(conn->io_data.in_disabled);
    testrun(conn->messages < count);
    testrun(conn->io_data.out.bytes <= size + 8192);
    testrun(conn->io_data.in.buffer);
    testrun(conn->io_data.in.buffer->length <= OV_SSL_MAX_BUFFER + 200);

    /* What waits are whole requests: not an incomplete one of a slow peer,
     * which is closed (verified: not closed for being idle either) */

    const uint64_t now = ov_time_get_current_time_usecs();
    conn->tls.peer_verified = true;
    testrun(!timed_out(conn, now));

    // (less than the time to take the answer, see below)
    const uint64_t incomplete_usec = io->config.limits.incomplete_timeout_usec;
    io->config.limits.incomplete_timeout_usec = 1000 * 1000;
    testrun(!timed_out(conn, now + 10 * 1000 * 1000));

    /* A client which takes nothing of its answer is closed all the same */
    uint64_t stall_usec = io->config.limits.idle_timeout_usec;
    if (conn->io_data.file_stream.active) {
        stall_usec = io->config.limits.timeout_usec;
        if (stall_usec < 30 * 1000 * 1000)
            stall_usec = 30 * 1000 * 1000;
    }
    testrun(!timed_out(conn, now + stall_usec - 10 * 1000 * 1000));
    testrun(timed_out(conn, now + stall_usec));
    io->config.limits.incomplete_timeout_usec = incomplete_usec;
    conn->tls.peer_verified = false;

    // (2) the client reads: each answer is complete, in order

    const size_t max = count * (size + 2000);
    char *got = calloc(1, max + 1);
    testrun(got);
    size_t len = 0;
    bool ended = false;

    const uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < 60 * 1000 * 1000) {

        ERR_clear_error();
        int bytes = SSL_read(client.ssl, got + len, (int)(max - len));

        if (bytes > 0) {
            len += (size_t)bytes;
            continue;
        }

        if (SSL_ERROR_WANT_READ != SSL_get_error(client.ssl, bytes)) {
            ended = true;
            break;
        }

        // no other event: the loop goes on by itself
        loop->run(loop, 1000);

        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
        if (!half_close && conn && (count == conn->messages) &&
            !out_pending(conn) && (1 > SSL_pending(client.ssl))) {

            bytes = SSL_read(client.ssl, got + len, (int)(max - len));
            if (bytes <= 0)
                break;
            len += (size_t)bytes;
        }
    }

    size_t pos = 0;

    for (size_t i = 0; i < count; i++) {

        testrun(pos < len);
        testrun(0 == strncmp(got + pos, "HTTP/1.1 200 ", 13));
        char *body = strstr(got + pos, "\r\n\r\n");
        testrun(body);
        pos = (size_t)(body + 4 - got);
        testrun(pos + size <= len);
        testrun(0 == memcmp(got + pos, content, size));
        pos += size;
    }

    testrun(pos == len);

    // (3) open for the next request, or closed if the client is done

    testrun(ended == half_close);
    testrun(half_close != has_connection(io, socket));

    if (!half_close) {

        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
        testrun(!conn->io_data.in_paused);
        testrun(!conn->io_data.in_disabled);
        testrun(!conn->io_data.out_enabled);

        testrun(request_size == SSL_write(client.ssl, request, request_size));

        for (size_t i = 0; (i < 1000) && (count == conn->messages); i++)
            loop->run(loop, 1000);

        testrun(count + 1 == conn->messages);
    }

    peer_free(&client);
    free(got);
    free(requests);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return 1;
}

/*----------------------------------------------------------------------------*/

int check_pipelined_requests_wait_for_output(void) {

    /* A client which sends many requests at once and does not read: one
     * answer is kept in memory, not the ones of all of them. One which reads
     * gets all answers, however large they are together. */

    const size_t size = 2 * 1000 * 1000;
    uint8_t *content = calloc(1, size);
    testrun(content);

    // (no 'H': an answer is not found within a file)
    for (size_t i = 0; i < size; i++)
        content[i] = (uint8_t)('a' + (i % 23));

    // sent as a stream, and read at once
    testrun(write_test_file("large.bin", content, size));
    testrun(write_test_file("medium.bin", content, 60000));

    testrun(1 == pipelined_requests("large.bin", content, size, 5, false));
    testrun(1 == pipelined_requests("large.bin", content, size, 5, true));
    testrun(1 == pipelined_requests("medium.bin", content, 60000, 400, false));
    testrun(1 == pipelined_requests("medium.bin", content, 60000, 400, true));

    free(content);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_paused_connection_of_a_peer_which_goes(void) {

    /* The output can not be sent any more, and the input is not watched:
     * the connection is closed all the same, without a timeout */

    uint8_t content[60000] = {0};
    memset(content, 'a', sizeof(content));
    testrun(write_test_file("gone.bin", content, sizeof(content)));

    record data = {0};
    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    int fd = -1;
    tls_peer client = {.fd = -1};
    Connection *conn =
        server_connection(io, &data, io->domain.array[0].context.tls,
                          OV_IO_WEB_CONNECTION, &fd);
    testrun(conn);
    const int socket = conn->socket;
    testrun(small_send_buffer(socket));
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    testrun(set_events(io, conn, false));

    const char *requests =
        "GET /gone.bin HTTP/1.1\r\nHost: " DOMAIN_ONE "\r\n\r\n"
        "GET /gone.bin HTTP/1.1\r\nHost: " DOMAIN_ONE "\r\n\r\n";
    testrun((int)strlen(requests) ==
            SSL_write(client.ssl, requests, (int)strlen(requests)));

    for (size_t i = 0; (i < 1000) && !conn->io_data.in_paused; i++)
        loop->run(loop, 1000);

    testrun(conn->io_data.in_paused);
    testrun(1 == conn->messages);

    peer_free(&client);

    for (size_t i = 0; (i < 1000) && has_connection(io, socket); i++)
        loop->run(loop, 1000);

    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

int check_tls_setup_variants(void) {

    record data = {0};
    ov_event_loop *loop = NULL;
    int sp[2] = {-1, -1};
    int peer = -1;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    /* (1) the context of a listener: a PQC policy which is none is no
     * context, the classical one is */

    Connection *conn = plain_connection(io, NULL, &peer);
    testrun(conn);
    conn->type = OV_IO_LISTENER;
    conn->config.socket.type = TLS;
    conn->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);

    conn->config.ssl.pqc = (ov_pqc_policy)99;
    testrun(!open_listener_ctx(io, conn));
    testrun(NULL == conn->tls.ctx);
    ERR_clear_error();

    conn->config.ssl.pqc = OV_PQC_POLICY_CLASSICAL;
    testrun(open_listener_ctx(io, conn));
    testrun(conn->tls.ctx);
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(conn->tls.ctx));
    testrun(TLS1_3_VERSION == SSL_CTX_get_max_proto_version(conn->tls.ctx));
    testrun(0 == strcmp(DOMAIN_ONE, (const char *)SSL_CTX_get_ex_data(
                                        conn->tls.ctx, g_ctx_domain_index)));

    testrun(ov_io_close(io, conn->socket));
    close(peer);

    /* (2) the setup of a client */

    // a PQC policy which is none: no connection
    ov_io_socket_config config =
        client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    config.ssl.pqc = (ov_pqc_policy)99;

    testrun(nonblocking_pair(sp));
    testrun(-1 == register_client_connection(io, sp[0], config, false));
    testrun(0 == ov_dict_count(io->connections));
    testrun(0 == data.connected);
    testrun(1 == data.closed);
    close(sp[1]);
    ERR_clear_error();

    // TLS 1.2 is allowed if configured, with the configured depth
    config = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    config.ssl.allow_tls12 = true;
    config.ssl.verify_depth = 9;
    config.ssl.pqc = OV_PQC_POLICY_CLASSICAL;

    testrun(nonblocking_pair(sp));
    int socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);
    testrun(1 == data.connected);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(conn->tls.ctx);
    testrun(conn->tls.ssl);
    testrun(TLS1_2_VERSION == SSL_CTX_get_min_proto_version(conn->tls.ctx));
    testrun(9 == SSL_CTX_get_verify_depth(conn->tls.ctx));
    testrun(9 == conn->config.ssl.verify_depth);
    testrun(SSL_VERIFY_PEER == SSL_CTX_get_verify_mode(conn->tls.ctx));

    testrun(ov_io_close(io, socket));
    testrun(2 == data.closed);
    close(sp[1]);

    // a directory of CA certificates in place of a file
    config = client_config(&data, "127.0.0.1", DOMAIN_ONE, NULL);
    strncpy(config.ssl.ca.path, test_dir, PATH_MAX - 1);

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);
    testrun(2 == data.connected);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(conn->tls.ssl);
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(conn->tls.ctx));
    testrun(4 == SSL_CTX_get_verify_depth(conn->tls.ctx));

    testrun(ov_io_close(io, socket));
    testrun(3 == data.closed);
    close(sp[1]);

    // both, file and directory
    config = client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    strncpy(config.ssl.ca.path, test_dir, PATH_MAX - 1);

    testrun(nonblocking_pair(sp));
    socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);
    testrun(3 == data.connected);
    testrun(ov_io_close(io, socket));
    testrun(4 == data.closed);
    close(sp[1]);

    /* (3) a domain is enabled with a path only */

    testrun(0 == io->domain.size);
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, NULL, NULL,
                                 NULL));
    testrun(0 == io->domain.size);
    testrun(NULL == ov_io_get_domain(io, DOMAIN_ONE));

    char long_path[PATH_MAX + 1] = {0};
    memset(long_path, 'a', PATH_MAX);
    long_path[0] = '/';
    testrun(!ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, long_path,
                                 NULL, NULL));
    testrun(0 == io->domain.size);

    testrun(ov_io_enable_domain(io, DOMAIN_ONE, cert_one, key_one, test_dir,
                                NULL, NULL));
    testrun(1 == io->domain.size);
    testrun(-1 == io->domain.default_domain);

    /* (4) a TLS listener without certificate of its own: a connection
     * starts with the first domain if none is the default */

    data = (record){0};

    ov_io_socket_config listen = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"}),
        .callbacks = record_callbacks(&data)};

    int listener = ov_io_open_listener(io, listen);
    testrun(-1 != listener);

    Connection *listener_conn =
        ov_dict_get(io->connections, (void *)(intptr_t)listener);
    testrun(listener_conn);
    testrun(NULL == listener_conn->tls.ctx);

    int client = connect_client(listen.socket, listener);
    testrun(-1 != client);

    testrun(accept_tls(listener, OV_EVENT_IO_IN, io));
    testrun(1 == data.accepted);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)data.socket);
    testrun(conn);
    testrun(conn->tls.ssl);
    testrun(io->domain.array[0].context.tls == SSL_get_SSL_CTX(conn->tls.ssl));
    testrun(!conn->tls.handshaked);

    testrun(ov_io_close(io, data.socket));
    testrun(1 == data.closed);
    close(client);

    /* (5) ... and none without any domain: the connection which was
     * accepted is closed, the listener is not */

    ov_domain *domains = io->domain.array;
    io->domain.size = 0;

    client = connect_client(listen.socket, listener);
    testrun(-1 != client);

    testrun(!accept_tls(listener, OV_EVENT_IO_IN, io));
    testrun(2 == data.accepted);
    testrun(2 == data.closed);
    testrun(1 == ov_dict_count(io->connections));
    testrun(has_connection(io, listener));
    testrun(!has_connection(io, data.socket));
    testrun(wait_readable(client));
    testrun(socket_closed(client));
    close(client);

    io->domain.array = domains;
    io->domain.size = 1;

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pipelined_request_during_file_stream(void) {

    /* A request which arrives while the file of the request before is
     * streamed: its answer was sent before the next chunk of the file,
     * within the body of the first answer. */

    // more than is pumped at once: the stream is open after the first send
    const size_t size = OV_IO_HTTP_STREAM_BURST + OV_IO_HTTP_STREAM_CHUNK + 1000;
    const size_t max = size + 16384;

    uint8_t *content = calloc(1, size);
    char *got = calloc(1, max + 1);
    testrun(content);
    testrun(got);

    for (size_t i = 0; i < size; i++)
        content[i] = (uint8_t)('a' + (i % 23));

    char path[PATH_MAX] = {0};
    testrun(test_file(path, test_dir, "stream.bin"));
    FILE *fp = fopen(path, "wb");
    testrun(fp);
    testrun(1 == fwrite(content, size, 1, fp));
    testrun(0 == fclose(fp));
    testrun(test_file(path, test_dir, "small.txt"));
    fp = fopen(path, "wb");
    testrun(fp);
    testrun(1 == fwrite("0123456789", 10, 1, fp));
    testrun(0 == fclose(fp));

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    int fd = -1;
    tls_peer client = {.fd = -1};

    Connection *conn =
        server_connection(io, &data, io->domain.array[0].context.tls,
                          OV_IO_WEB_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));
    testrun(conn->tls.handshaked);
    testrun(0 == strcmp(DOMAIN_ONE, conn->domain));

    const char *requests = "GET /stream.bin HTTP/1.1\r\nHost: " DOMAIN_ONE
                           "\r\n\r\n"
                           "GET /small.txt HTTP/1.1\r\nHost: " DOMAIN_ONE
                           "\r\n\r\n";

    testrun((int)strlen(requests) ==
            SSL_write(client.ssl, requests, (int)strlen(requests)));
    testrun(tls_event(socket, OV_EVENT_IO_IN, io));

    size_t len = 0;

    for (size_t i = 0; i < 100000; i++) {

        ERR_clear_error();
        int bytes = SSL_read(client.ssl, got + len, (int)(max - len));

        if (bytes > 0) {
            len += (size_t)bytes;
            continue;
        }

        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);

        if (!conn || conn->closing || !out_pending(conn))
            break;

        if (!tls_event(socket, OV_EVENT_IO_OUT, io))
            break;
    }

    testrun(has_connection(io, socket));

    // the first answer: complete and unchanged
    testrun(0 == strncmp(got, "HTTP/1.1 200 ", 13));
    char *body = strstr(got, "\r\n\r\n");
    testrun(body);
    body += 4;
    testrun(len >= (size_t)(body - got) + size);
    testrun(0 == memcmp(body, content, size));

    // behind it the second one
    char *second = body + size;
    size_t second_len = len - (size_t)(second - got);
    testrun(second_len > 13 + 10);
    testrun(0 == strncmp(second, "HTTP/1.1 200 ", 13));
    testrun(0 == strcmp(second + second_len - 14, "\r\n\r\n0123456789"));
    testrun(NULL == strstr(second + 13, "HTTP/1.1 "));

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(!conn->io_data.file_stream.active);
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);

    testrun(ov_io_close(io, socket));
    peer_free(&client);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    free(content);
    free(got);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Answers input with output, the connection stays open (keep-alive) */
static bool respond_only(void *userdata, int socket, const char *domain,
                         const ov_memory_pointer buffer) {

    UNUSED(domain);
    UNUSED(buffer);

    responder *r = (responder *)userdata;
    r->calls++;

    Connection *conn = ov_dict_get(r->io->connections, (void *)(intptr_t)socket);

    if (conn)
        io_send(r->io, conn,
                (ov_memory_pointer){.start = r->message, .length = r->size});

    return true;
}

/*----------------------------------------------------------------------------*/

int check_half_close_with_output_pending(void) {

    /* A peer which is done sending (close of TLS, shutdown of the write
     * side of its socket) while output for it waits, on a connection
     * which is NOT about to be closed (a keep-alive response, a file): the
     * end of its input closed the connection at once and the rest of the
     * output was lost. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const size_t total = 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    for (size_t i = 0; i < total; i++)
        message[i] = (uint8_t)(i % 241);

    responder resp = {.io = io, .message = message, .size = total};

    /* (0) output waits, then the end of the input
     * (1) a request and the end of the input with one event, answered
     *     without a close of the connection */

    for (size_t n = 0; n < 2; n++) {

        Connection *conn = server_connection(io, (0 == n) ? &data : NULL, ctx,
                                             OV_IO_CONNECTION, &fd);
        testrun(conn);
        int socket = conn->socket;
        testrun(small_send_buffer(socket));

        if (1 == n)
            conn->config.callbacks =
                (ov_io_callback){.userdata = &resp, .io = respond_only};

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        if (0 == n) {
            testrun(io_send(io, conn, (ov_memory_pointer){.start = message,
                                                          .length = total}));
            testrun(out_pending(conn));
        } else {
            testrun(7 == SSL_write(client.ssl, "request", 7));
        }

        testrun(!conn->closing);

        testrun(0 == SSL_shutdown(client.ssl));
        testrun(0 == shutdown(fd, SHUT_WR));
        testrun(wait_readable(socket));

        for (size_t i = 0; (i < 3) && !conn->io_data.in_eof; i++) {

            testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
            testrun(has_connection(io, socket));
        }

        // open still, to be closed once the output is sent
        testrun((int)n == resp.calls);
        testrun((int)n == data.closed); // (the one of the first round)
        testrun(conn->closing);
        testrun(conn->close_after_flush);
        testrun(conn->io_data.in_eof);
        testrun(conn->io_data.in_disabled);
        testrun(out_pending(conn));

        size_t got = 0;
        memset(received, 0, total);

        for (size_t i = 0; (i < 100000) && (got < total); i++) {

            int r = SSL_read(client.ssl, received + got, (int)(total - got));

            if (r > 0) {
                got += (size_t)r;
                continue;
            }

            testrun(SSL_ERROR_WANT_READ == SSL_get_error(client.ssl, r));
            testrun(has_connection(io, socket));
            testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
        }

        testrun(got == total);
        testrun(0 == memcmp(message, received, total));

        if (has_connection(io, socket))
            testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

        testrun(!has_connection(io, socket));

        if (0 == n) {
            testrun(1 == data.closed);
            testrun(0 == data.io_calls);
        }

        peer_free(&client);
    }

    // nothing to send: closed at once, as before

    Connection *conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    int socket = conn->socket;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(0 == SSL_shutdown(client.ssl));
    testrun(0 == shutdown(fd, SHUT_WR));
    testrun(wait_readable(socket));

    for (size_t i = 0; (i < 3) && has_connection(io, socket); i++)
        testrun(tls_event(socket, OV_EVENT_IO_IN, io));

    testrun(!has_connection(io, socket));
    testrun(2 == data.closed);
    peer_free(&client);

#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF

    /* (Only with SSL_OP_IGNORE_UNEXPECTED_EOF, see ov_domain.c: without
     * it, an OpenSSL older than 3.0 or a LibreSSL, the end of the input
     * without a close notify is a broken connection, closed at once.) */

    /* Output waits, the peer is done sending without a close of TLS (a
     * shutdown of the write side of its socket only, as many peers do):
     * this was a broken connection, closed at once, and the peer which
     * read still never got the output. It is the end of the input as
     * the close of TLS is: the output is sent, then the connection
     * closed. */

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(small_send_buffer(socket));

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));

    testrun(0 == shutdown(fd, SHUT_WR));
    testrun(wait_readable(socket));

    for (size_t i = 0; (i < 3) && !conn->io_data.in_eof; i++) {

        testrun(tls_event(socket, OV_EVENT_IO_IN, io));
        testrun(has_connection(io, socket));
    }

    testrun(2 == data.closed);
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(conn->io_data.in_eof);
    testrun(out_pending(conn));

    size_t got = 0;
    memset(received, 0, total);

    for (size_t i = 0; (i < 100000) && (got < total); i++) {

        int r = SSL_read(client.ssl, received + got, (int)(total - got));

        if (r > 0) {
            got += (size_t)r;
            continue;
        }

        testrun(SSL_ERROR_WANT_READ == SSL_get_error(client.ssl, r));
        testrun(has_connection(io, socket));
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(got == total);
    testrun(0 == memcmp(message, received, total));

    if (has_connection(io, socket))
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

    testrun(!has_connection(io, socket));
    testrun(3 == data.closed);
    peer_free(&client);

#else

    data.closed++;

#endif

    // ... but a peer which is gone is closed at once (nothing to send to)

    conn = server_connection(io, &data, ctx, OV_IO_CONNECTION, &fd);
    testrun(conn);
    socket = conn->socket;
    testrun(small_send_buffer(socket));

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(handshake(io, socket, &client));

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));

    peer_free(&client);

    for (size_t i = 0; (i < 3) && has_connection(io, socket); i++)
        testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

    testrun(!has_connection(io, socket));
    testrun(4 == data.closed);

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Collects the input of a connection */
typedef struct collector {

    ov_io *io;

    uint8_t *data;
    size_t size;
    size_t bytes;

    int calls;
    int closed;

    // what the callback is to do
    bool close_in_io;

} collector;

/*----------------------------------------------------------------------------*/

static bool collect_io(void *userdata, int socket, const char *domain,
                       const ov_memory_pointer buffer) {

    UNUSED(domain);

    collector *c = (collector *)userdata;
    c->calls++;

    // (no subtraction which wraps: checked before)
    if ((c->bytes <= c->size) && (buffer.length <= c->size - c->bytes))
        memcpy(c->data + c->bytes, buffer.start, buffer.length);

    c->bytes += buffer.length;

    if (c->close_in_io)
        ov_io_close(c->io, socket);

    return true;
}

/*----------------------------------------------------------------------------*/

static void collect_close(void *userdata, int socket) {

    UNUSED(socket);

    collector *c = (collector *)userdata;
    c->closed++;
}

/*----------------------------------------------------------------------------*/

/* Best effort: the tests which use it hold for any size of the buffers */
static void large_buffers(int socket) {

    int size = 1024 * 1024;
    setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
    setsockopt(socket, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
}

/*----------------------------------------------------------------------------*/

/* Writes records of 4096 bytes of message for as long as the socket takes
 * them, up to size bytes.
 *
 * @returns the number of bytes of the records which were written as a
 * whole. *whole is false if a record was written in part (the socket was
 * full): TLS of the peer is of no use any more then. */
static size_t peer_write_records(tls_peer *peer, const uint8_t *message,
                                 size_t size, bool *whole) {

    size_t sent = 0;
    *whole = true;

    while (sent < size) {

        size_t len = size - sent;
        if (len > 4096)
            len = 4096;

        ERR_clear_error();

        if ((int)len != SSL_write(peer->ssl, message + sent, (int)len)) {
            *whole = false;
            break;
        }

        sent += len;
    }

    return sent;
}

/*----------------------------------------------------------------------------*/

int check_input_with_close_is_delivered(void) {

    /* The end of a peer which sent more than one record, reported
     * together with the input (kqueue, poll of macOS): the records TLS
     * had taken from the socket were delivered, the rest was lost with
     * the close. */

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const size_t total = 300 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    for (size_t i = 0; i < total; i++)
        message[i] = (uint8_t)(i % 241);

    collector c = {.io = io, .data = received, .size = total};
    const ov_io_callback callbacks = {
        .userdata = &c, .io = collect_io, .close = collect_close};

    /* (0) with a close of TLS and of the socket
     * (1) with a close of the socket only
     * (2) the connection is closed by its callback: no more input
     *
     * ... each of them with the close reported together with the input,
     * and without IN: a loop MAY report the end by an event of its own
     * while input is unread still (kqueue: OUT|CLOSE of the write filter).
     * Closed at once, all of the input was lost. */

    const uint8_t close_events[] = {OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE,
                                    OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE,
                                    OV_EVENT_IO_CLOSE,
                                    OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR,
                                    OV_EVENT_IO_ERR};

    for (size_t n = 0; n < 3 * sizeof(close_events); n++) {

        const uint8_t close_event = close_events[n / 3];
        const size_t how = n % 3;

        Connection *conn =
            server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        conn->config.callbacks = callbacks;
        int socket = conn->socket;

        large_buffers(socket);
        large_buffers(fd);

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        c.close_in_io = (2 == how);
        memset(received, 0, total);

        bool whole = false;
        size_t sent = peer_write_records(&client, message, total, &whole);
        testrun(sent > 0);

        if (whole && (0 == how))
            SSL_shutdown(client.ssl);

        // (a socketpair: what is sent is there at once)
        peer_free(&client);

        for (size_t i = 0; (i < 3) && has_connection(io, socket); i++)
            testrun(tls_event(socket, close_event, io));

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);

        if (2 == how) {

            testrun(1 == c.calls);

        } else {

            testrun(sent == c.bytes);
            testrun(0 == memcmp(message, received, sent));
        }
    }

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_input_budget(void) {

    /* A peer which sent a socket full of tiny records and closed: one
     * event called the callback for each of them, the other connections
     * of the loop waited until all were delivered. At most input_budget
     * calls for one event, the rest is read by a deferred action: all of
     * it is delivered, then the close. */

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);
    testrun(OV_IO_INPUT_BUDGET == io->input_budget);

    const size_t budget = 8;
    io->input_budget = budget;

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const uint8_t record[] = "0123456789";
    const size_t size = sizeof(record) - 1;

    uint8_t received[(OV_IO_INPUT_BUDGET + 1) * 16] = {0};

    collector c = {.io = io, .data = received, .size = sizeof(received)};
    const ov_io_callback callbacks = {
        .userdata = &c, .io = collect_io, .close = collect_close};

    // budget - 1, budget, budget + 1 records
    for (size_t records = budget - 1; records <= budget + 1; records++) {

        Connection *conn =
            server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        conn->config.callbacks = callbacks;
        int socket = conn->socket;

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(received, 0, sizeof(received));

        for (size_t i = 0; i < records; i++)
            testrun((int)size == SSL_write(client.ssl, record, (int)size));

        SSL_shutdown(client.ssl);
        peer_free(&client);

        testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

        if (records < budget) {

            testrun(!has_connection(io, socket));
            testrun((int)records == c.calls);

        } else {

            // the rest is deferred, nothing is lost
            testrun(has_connection(io, socket));
            testrun((int)budget == c.calls);
            testrun(0 == c.closed);

            for (size_t i = 0; (i < 100) && has_connection(io, socket); i++)
                loop->run(loop, 1000);
        }

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun((int)records == c.calls);
        testrun(records * size == c.bytes);

        for (size_t i = 0; i < records; i++)
            testrun(0 == memcmp(received + i * size, record, size));
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_failed_flush_reads_input(void) {

    /* A write which fails (the peer is gone) closes the connection, but
     * what the peer sent before it went is delivered first, as for a TCP
     * connection (see io_stream). TLS closed at once, it was lost: the
     * write to a socketpair whose peer is closed fails at once (EPIPE),
     * so the old order (flush, then read) fails the first check below. */

    signal(SIGPIPE, SIG_IGN);

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    uint8_t received[64] = {0};
    collector c = {.io = io, .data = received, .size = sizeof(received)};

    /* kqueue reports the end of the peer to the write filter as OUT|CLOSE,
     * epoll as OUT|IN|CLOSE. (Of an event with OUT only nothing is read:
     * TLS reads nothing after the failed write.) */
    const uint8_t close_events[] = {OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE,
                                    OV_EVENT_IO_OUT | OV_EVENT_IO_IN |
                                        OV_EVENT_IO_CLOSE};

    for (size_t n = 0; n < sizeof(close_events); n++) {

        Connection *conn =
            server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        conn->config.callbacks = (ov_io_callback){
            .userdata = &c, .io = collect_io, .close = collect_close};
        int socket = conn->socket;

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(received, 0, sizeof(received));

        testrun(7 == SSL_write(client.ssl, "request", 7));

        /* What the server sent (its tickets) is taken first: closed with
         * input unread, the socket of the server is reset (Linux), its
         * read fails, and the end is a broken connection instead of an
         * end of the input (closed at once, either way). */
        uint8_t unread[4096];
        while (0 < recv(fd, unread, sizeof(unread), MSG_DONTWAIT))
            ;

        peer_free(&client);

        ov_buffer *answer = ov_buffer_from_string("answer");
        testrun(answer);
        testrun(ov_list_queue_push(conn->io_data.out.queue, answer));
        conn->io_data.out.bytes += answer->length;

        testrun(tls_event(socket, close_events[n], io));

        /* The input is read, up to its end (the peer is gone without a
         * close of TLS: an end of the input, see
         * SSL_OP_IGNORE_UNEXPECTED_EOF), the output waits for the flush
         * before the close */
        testrun(1 == c.calls);
        testrun(7 == c.bytes);
        testrun(0 == memcmp(received, "request", 7));
        testrun(has_connection(io, socket));
        testrun(conn->closing);
        testrun(conn->close_after_flush);
        testrun(0 == c.closed);

        // closed by the failed flush
        testrun(tls_event(socket, OV_EVENT_IO_OUT, io));

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun(1 == c.calls);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

// how often the look before the flush was done, and if it is faked
static size_t tls_test_peer_looks = 0;
static bool tls_test_peer_there = false;

static bool tls_test_peer_may_read(int socket) {

    tls_test_peer_looks++;

    if (tls_test_peer_there)
        return true;

    return tls_peer_may_read(socket);
}

/*----------------------------------------------------------------------------*/

int check_input_budget_flushes(void) {

    /* A peer which sent more records than the input budget and is done
     * sending (a close is reported with the input, the only events which
     * read more than one record), while output for it waits: the read was
     * deferred before the flush of the event, and each deferred read and
     * each event of the loop deferred again, so the output (an answer,
     * the rest of a file) waited until all of the input was read. */

    signal(SIGPIPE, SIG_IGN);

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    const size_t budget = 2;
    io->input_budget = budget;

    SSL_CTX *ctx = io->domain.array[0].context.tls;

    int fd = -1;
    tls_peer client = {.fd = -1};

    const uint8_t record[] = "0123456789";
    const size_t size = sizeof(record) - 1;
    const size_t records = 5 * budget;

    uint8_t received[128] = {0};
    collector c = {.io = io, .data = received, .size = sizeof(received)};

    /* (0) the end of the input (kqueue, poll of macOS)
     * (1) the same with the writable event (epoll)
     * (2) the peer is gone, known before the flush (see tls_peer_may_read):
     *     no flush before the rest is deferred, the input is read all the
     *     same, then the connection is closed by the flush which fails
     * (3) the peer is gone, but not known before the flush (it went after
     *     the look): the flush fails, TLS reads nothing after it, the
     *     connection is closed at once */
    const uint8_t in_events[] = {OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE,
                                 OV_EVENT_IO_IN | OV_EVENT_IO_OUT |
                                     OV_EVENT_IO_CLOSE,
                                 OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE,
                                 OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE};

    for (size_t n = 0; n < sizeof(in_events); n++) {

        Connection *conn =
            server_connection(io, NULL, ctx, OV_IO_CONNECTION, &fd);
        testrun(conn);
        conn->config.callbacks = (ov_io_callback){
            .userdata = &c, .io = collect_io, .close = collect_close};
        int socket = conn->socket;

        testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(received, 0, sizeof(received));

        ov_buffer *answer = ov_buffer_from_string("answer");
        testrun(answer);
        testrun(ov_list_queue_push(conn->io_data.out.queue, answer));
        conn->io_data.out.bytes += answer->length;
        testrun(set_events(io, conn, true));

        for (size_t i = 0; i < records; i++)
            testrun((int)size == SSL_write(client.ssl, record, (int)size));

        testrun(1 >= SSL_shutdown(client.ssl));

        if (3 == n) {

            peer_free(&client);

            tls_test_peer_looks = 0;
            tls_test_peer_there = true;
            testrun(tls_event(socket, in_events[n], io));
            tls_test_peer_there = false;

            // closed by the flush which failed, nothing deferred
            testrun(1 == tls_test_peer_looks);
            testrun(!has_connection(io, socket));
            testrun(1 == c.closed);
            testrun((int)budget == c.calls);
            testrun(budget * size == c.bytes);

            for (size_t i = 0; i < budget; i++)
                testrun(0 == memcmp(received + i * size, record, size));

            // no deferred action for it
            loop->run(loop, 1000);
            testrun(1 == c.closed);
            testrun((int)budget == c.calls);
            continue;

        } else if (2 == n) {

            peer_free(&client);

            tls_test_peer_looks = 0;
            testrun(tls_event(socket, in_events[n], io));
            testrun((int)budget == c.calls);

            // known to be gone: deferred without a flush before
            testrun(1 == tls_test_peer_looks);
            testrun(has_connection(io, socket));
            testrun(conn->io_data.in_deferred);

            for (size_t i = 0; (i < 100) && has_connection(io, socket); i++)
                loop->run(loop, 1000);

        } else {

            testrun(0 == shutdown(fd, SHUT_WR));
            testrun(tls_event(socket, in_events[n], io));

            // the rest of the input is deferred ...
            testrun(has_connection(io, socket));
            testrun((int)budget == c.calls);
            testrun(conn->io_data.in_deferred);

            // ... the output is sent all the same
            char buffer[16] = {0};
            testrun(6 == peer_read(&client, buffer, sizeof(buffer)));
            testrun(0 == memcmp(buffer, "answer", 6));
            testrun(!out_pending(conn));

            for (size_t i = 0; (i < 100) && has_connection(io, socket); i++)
                loop->run(loop, 1000);

            peer_free(&client);
        }

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun((int)records <= c.calls);
        testrun(records * size == c.bytes);

        for (size_t i = 0; i < records; i++)
            testrun(0 == memcmp(received + i * size, record, size));
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_read_wants_write_with_close(void) {

    /* A read which had to write first while the socket takes no output
     * (the server does not read), reported with the end of the input of
     * the server (it is done sending, but MAY read still), left the
     * records behind it unread, and the close of the event discarded
     * them. It does not happen: a key update the server asks for is
     * answered with the next write (TLS 1.3), a renegotiation is refused
     * (TLS 1.2, SSL_OP_NO_RENEGOTIATION, see ov_pqc) without a write the
     * read waits for. All of the input is read with the event. */

    signal(SIGPIPE, SIG_IGN);

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, NULL);
    testrun(io);

    const uint8_t record[] = "0123456789";
    const size_t size = sizeof(record) - 1;
    const size_t records = 3;

    uint8_t received[64] = {0};
    collector c = {.io = io, .data = received, .size = sizeof(received)};

    ov_io_socket_config config =
        client_config(&data, "127.0.0.1", DOMAIN_ONE, cert_one);
    config.ssl.allow_tls12 = true;

    /* (0, 1) TLS 1.3, a key update (2, 3) TLS 1.2, a renegotiation
     * (0, 2) with output waiting for the server (1, 3) without */
    for (size_t n = 0; n < 4; n++) {

        const bool tls12 = (n >= 2);

        int sp[2] = {-1, -1};
        testrun(nonblocking_pair(sp));

        int socket = register_client_connection(io, sp[0], config, false);
        testrun(sp[0] == socket);

        Connection *conn =
            ov_dict_get(io->connections, (void *)(intptr_t)socket);
        testrun(conn);

        tls_peer server = {.fd = -1};
        testrun(server_peer(&server, sp[1], cert_one, key_one));
        if (tls12)
            testrun(1 ==
                    SSL_set_max_proto_version(server.ssl, TLS1_2_VERSION));

        int state = 0;
        for (size_t i = 0; (i < 50) && !((1 == state) && conn->tls.handshaked);
             i++) {

            if (0 == state)
                state = peer_handshake_step(&server);

            testrun(tls_event(socket, OV_EVENT_IO_IN, io));
            testrun(has_connection(io, socket));
        }

        testrun(1 == state);
        testrun(conn->tls.handshaked);
        testrun((tls12 ? TLS1_2_VERSION : TLS1_3_VERSION) ==
                SSL_version(conn->tls.ssl));

        conn->config.callbacks = (ov_io_callback){
            .userdata = &c, .io = collect_io, .close = collect_close};

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(received, 0, sizeof(received));

        // the socket takes no more output (the server reads none of it)
        uint8_t fill[4096] = {0};
        for (size_t chunk = sizeof(fill); chunk > 0; chunk /= 2) {
            while (0 < send(socket, fill, chunk, MSG_DONTWAIT))
                ;
            testrun((EAGAIN == errno) || (EWOULDBLOCK == errno) ||
                    (ENOBUFS == errno));
        }

        if (0 == n % 2) {
            ov_buffer *answer = ov_buffer_from_string("answer");
            testrun(answer);
            testrun(ov_list_queue_push(conn->io_data.out.queue, answer));
            conn->io_data.out.bytes += answer->length;
        }

        // the request, then records and the end of the input
        if (tls12) {
            testrun(1 == SSL_renegotiate(server.ssl));
            ERR_clear_error();
            SSL_do_handshake(server.ssl);
        } else {
            testrun(1 == SSL_key_update(server.ssl, SSL_KEY_UPDATE_REQUESTED));
        }

        for (size_t i = 0; i < records; i++)
            testrun((int)size == SSL_write(server.ssl, record, (int)size));

        testrun(1 >= SSL_shutdown(server.ssl));
        testrun(0 == shutdown(sp[1], SHUT_WR));

        testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

        // all of it is read, the output waits
        testrun(records * size == c.bytes);
        testrun(has_connection(io, socket) == (0 == n % 2));
        testrun((int)(n % 2) == c.closed);

        if (has_connection(io, socket))
            testrun(!conn->tls.read_wants_write);

        // the server reads (what it gets is no TLS: not looked at)
        while (0 < recv(sp[1], fill, sizeof(fill), MSG_DONTWAIT))
            ;

        for (size_t i = 0; (i < 10) && has_connection(io, socket); i++)
            testrun(tls_event(socket,
                              OV_EVENT_IO_OUT | OV_EVENT_IO_IN |
                                  OV_EVENT_IO_CLOSE,
                              io));

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun(records * size == c.bytes);
        testrun((int)records == c.calls);

        for (size_t i = 0; i < records; i++)
            testrun(0 == memcmp(received + i * size, record, size));

        peer_free(&server);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_sni_switch_adopts_verify(void) {

    /* a connection created with the context of a domain without client
     * certificates, switched by SNI to the one of an mTLS domain */
    SSL_CTX *plain = SSL_CTX_new(TLS_server_method());
    SSL_CTX *mtls = SSL_CTX_new(TLS_server_method());
    testrun(plain && mtls);

    SSL_CTX_set_verify(plain, SSL_VERIFY_NONE, NULL);
    SSL_CTX_set_verify(mtls, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                       NULL);
    SSL_CTX_set_verify_depth(mtls, 3);
    SSL_CTX_set_options(mtls, SSL_OP_NO_TICKET);
    SSL_CTX_set_num_tickets(mtls, 0);
    SSL_CTX_set_options(plain, SSL_OP_CIPHER_SERVER_PREFERENCE);
    SSL_CTX_clear_options(mtls, SSL_OP_CIPHER_SERVER_PREFERENCE);

    SSL *ssl = SSL_new(plain);
    testrun(ssl);
    testrun(SSL_VERIFY_NONE == SSL_get_verify_mode(ssl));

    testrun(SSL_set_SSL_CTX(ssl, mtls));
    tls_adopt_ctx_settings(ssl, mtls);

    testrun((SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT) ==
            SSL_get_verify_mode(ssl));
    testrun(3 == SSL_get_verify_depth(ssl));
    testrun(SSL_OP_NO_TICKET & SSL_get_options(ssl));
    testrun(!(SSL_OP_CIPHER_SERVER_PREFERENCE & SSL_get_options(ssl)));
    testrun(0 == SSL_get_num_tickets(ssl));

    // NULL is no harm
    tls_adopt_ctx_settings(NULL, mtls);
    tls_adopt_ctx_settings(ssl, NULL);

    SSL_free(ssl);
    SSL_CTX_free(plain);
    SSL_CTX_free(mtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tls_security_hardening(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    /* (1) client_certificate_verified() requires BOTH SSL_VERIFY_PEER and
     * SSL_VERIFY_FAIL_IF_NO_PEER_CERT so ca.file without client_ca cannot
     * grant peer_verified=true (idle-timeout bypass). */

    ov_io *io = io_open(&loop, dir_domains);
    testrun(io);

    int listener_peer = -1;
    Connection *listener = plain_connection(io, NULL, &listener_peer);
    testrun(listener);
    listener->type = OV_IO_LISTENER;
    listener->config.socket.type = TLS;
    // ca.file only (no client_ca): sets SSL_VERIFY_PEER without FAIL_IF_NO_PEER_CERT
    listener->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_two);
    testrun(open_listener_ctx(io, listener));

    int fd = -1;
    tls_peer client = {.fd = -1};
    Connection *conn = server_connection(io, &data, listener->tls.ctx,
                                         OV_IO_CONNECTION, &fd);
    testrun(conn);
    conn->config.ssl = listener->config.ssl;

    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(1 == SSL_use_certificate_file(client.ssl, cert_two,
                                          SSL_FILETYPE_PEM));
    testrun(1 == SSL_use_PrivateKey_file(client.ssl, key_two,
                                         SSL_FILETYPE_PEM));
    testrun(handshake(io, conn->socket, &client));
    testrun(conn->tls.handshaked);
    testrun(!conn->tls.peer_verified);
    testrun(!client_certificate_verified(conn->tls.ssl));
    testrun(ov_io_close(io, conn->socket));
    peer_free(&client);

    /* (2) Dedicated TLS listener without SNI copies conn->config.ssl.domain
     * instead of the global HTTPS default_domain (which is DOMAIN_TWO here). */

    conn = server_connection(io, &data, listener->tls.ctx, OV_IO_CONNECTION,
                             &fd);
    testrun(conn);
    conn->config.ssl = listener->config.ssl;
    testrun(client_peer(&client, fd, cert_one, NULL));
    testrun(handshake(io, conn->socket, &client));
    testrun(conn->tls.handshaked);
    testrun(!conn->tls.sni_present);
    testrun(0 == strcmp(DOMAIN_ONE, conn->domain));
    testrun(ov_io_close(io, conn->socket));
    peer_free(&client);

    testrun(ov_io_close(io, listener->socket));
    close(listener_peer);

    // With client_ca configured, client_certificate_verified() returns true
    listener = plain_connection(io, NULL, &listener_peer);
    testrun(listener);
    listener->type = OV_IO_LISTENER;
    listener->config.socket.type = TLS;
    listener->config.ssl = ssl_config(DOMAIN_ONE, cert_one, key_one, cert_one);
    strncpy(listener->config.ssl.ca.client_ca, cert_two, PATH_MAX - 1);
    testrun(open_listener_ctx(io, listener));

    conn = server_connection(io, &data, listener->tls.ctx, OV_IO_CONNECTION,
                             &fd);
    testrun(conn);
    conn->config.ssl = listener->config.ssl;
    testrun(client_peer(&client, fd, cert_one, DOMAIN_ONE));
    testrun(1 == SSL_use_certificate_file(client.ssl, cert_two,
                                          SSL_FILETYPE_PEM));
    testrun(1 == SSL_use_PrivateKey_file(client.ssl, key_two,
                                         SSL_FILETYPE_PEM));
    testrun(handshake(io, conn->socket, &client));
    testrun(conn->tls.handshaked);
    testrun(conn->tls.peer_verified);
    testrun(client_certificate_verified(conn->tls.ssl));
    testrun(ov_io_close(io, conn->socket));
    peer_free(&client);

    // ov_io_update_certificate rejects invalid magic
    uint64_t not_io = 0;
    ov_io_ssl_config two = ssl_config(DOMAIN_TWO, cert_two, key_two, cert_two);
    testrun(!ov_io_update_certificate((ov_io *)&not_io, listener->socket, &two));

    testrun(ov_io_close(io, listener->socket));
    close(listener_peer);

    /* (3) FIFO paths on cert/key/ca/client_ca are rejected immediately without
     * blocking the event loop. */

    char fifo[PATH_MAX] = {0};
    int flen = snprintf(fifo, sizeof(fifo), "%s/tls_test_fifo", test_dir);
    testrun((flen > 0) && ((size_t)flen < sizeof(fifo)));
    unlink(fifo);
    testrun(0 == mkfifo(fifo, 0600));

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);

    ov_io_ssl_config cfg = ssl_config(DOMAIN_ONE, fifo, key_one, NULL);
    testrun(!load_certificate(ctx, &cfg));

    cfg = ssl_config(DOMAIN_ONE, cert_one, fifo, NULL);
    testrun(!load_certificate(ctx, &cfg));

    cfg = ssl_config(DOMAIN_ONE, NULL, NULL, fifo);
    testrun(!load_verify_locations(ctx, &cfg));

    cfg = ssl_config(DOMAIN_ONE, NULL, NULL, cert_one);
    strncpy(cfg.ca.client_ca, fifo, PATH_MAX - 1);
    testrun(!load_verify_locations(ctx, &cfg));

    SSL_CTX_free(ctx);

    int sp[2] = {-1, -1};
    testrun(nonblocking_pair(sp));
    ov_io_socket_config ccfg = client_config(&data, "127.0.0.1", DOMAIN_ONE,
                                             fifo);
    testrun(-1 == register_client_connection(io, sp[0], ccfg, false));
    close(sp[1]);
    unlink(fifo);

    /* (4) RFC 6066: client does NOT send IP literals in TLS SNI, while still
     * enforcing IP SAN verification. */

    const char *ip_domains[] = {"127.0.0.1", "::1"};
    for (size_t i = 0; i < 2; i++) {
        testrun(nonblocking_pair(sp));
        ccfg = client_config(&data, "127.0.0.1", ip_domains[i], cert_ip);
        int sock = register_client_connection(io, sp[0], ccfg, false);
        testrun(sp[0] == sock);

        conn = ov_dict_get(io->connections, (void *)(intptr_t)sock);
        testrun(conn);
        testrun(NULL ==
                SSL_get_servername(conn->tls.ssl, TLSEXT_NAMETYPE_host_name));

        X509_VERIFY_PARAM *param = SSL_get0_param(conn->tls.ssl);
        testrun(param);
        char *ip = X509_VERIFY_PARAM_get1_ip_asc(param);
        testrun(ip);
        testrun(same_address(ip_domains[i], ip));
        OPENSSL_free(ip);

        testrun(ov_io_close(io, sock));
        close(sp[1]);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct free_in_callback {

    ov_io *io;
    bool in_close;
    int io_calls;
    int closed;

} free_in_callback;

static bool free_in_io(void *userdata, int socket, const char *domain,
                       const ov_memory_pointer buffer) {

    UNUSED(socket);
    UNUSED(domain);
    UNUSED(buffer);

    free_in_callback *self = userdata;
    self->io_calls++;
    if (!self->in_close)
        ov_io_free(self->io);
    return true;
}

static void free_in_closed(void *userdata, int socket) {

    UNUSED(socket);

    free_in_callback *self = userdata;
    self->closed++;
    if (self->in_close)
        ov_io_free(self->io);
}

/* ov_io_free within a callback of a TLS connection: nothing is delivered any
 * more, and nothing uses the io afterwards (see the address sanitizer) */
int check_free_within_callback(void) {

    ov_event_loop *loop = NULL;

    for (size_t i = 0; i < 2; i++) {

        record data = {0};
        free_in_callback self = {.in_close = (1 == i)};

        ov_io *io = io_open(&loop, dir_domains);
        testrun(io);
        self.io = io;

        int fd = -1;
        Connection *conn =
            server_connection(io, &data, io->domain.array[0].context.tls,
                              OV_IO_CONNECTION, &fd);
        testrun(conn);
        int socket = conn->socket;

        tls_peer client = {.fd = -1};
        testrun(client_peer(&client, fd, NULL, DOMAIN_ONE));
        testrun(handshake(io, socket, &client));

        conn->config.callbacks = (ov_io_callback){
            .userdata = &self, .io = free_in_io, .close = free_in_closed};

        // two records, one event
        testrun(1 == SSL_write(client.ssl, "a", 1));
        testrun(1 == SSL_write(client.ssl, "b", 1));

        testrun(tls_event(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
        testrun(1 == self.closed);
        testrun((self.in_close ? 2 : 1) == self.io_calls);

        peer_free(&client);
        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A private key others may access, or its group may write, is refused; the
 * group may read it (root:openvocs 0640) */
static int check_private_key_mode(void) {

    char path[] = "/tmp/ov_io_key_mode_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    testrun(1 == write(fd, "k", 1));
    close(fd);

    static const struct {
        mode_t mode;
        bool accepted;
    } modes[] = {
        {0600, true},  {0400, true},  {0640, true},  {0644, false},
        {0604, false}, {0602, false}, {0601, false}, {0620, false},
        {0660, false}, {0666, false},
    };

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        testrun(0 == chmod(path, modes[i].mode));
        testrun(modes[i].accepted ==
                io_check_regular_readable_file(path, true));
        // no private key: no check of its mode
        testrun(io_check_regular_readable_file(path, false));
    }

    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_io_tls", tls_init, test_parse_sni_extension,
            test_load_certificate, test_load_verify_locations,
            test_open_listener_ctx,
            test_listener_resumes_sessions, test_load_domains,
            test_sni_domain_selection, test_sni_listener_certificate,
            test_update_certificate,
            test_handshake_states, test_tls_io,
            check_close_after_flush_input,
            check_close_after_flush_half_close,
            check_close_after_flush_progress,
            check_tls_output_progress,
            check_half_close_with_output_pending,
            check_input_with_close_is_delivered, check_input_budget,
            check_failed_flush_reads_input, check_input_budget_flushes,
            check_read_wants_write_with_close,
            check_tls_event_records,
            check_sni_and_domain_arguments, test_accept_tls,
            test_init_ssl_client, test_client_verifies_peer_name,
            test_client_handshake_states, test_enable_domain,
            check_tls_setup_variants,
            check_pipelined_request_during_file_stream,
            check_pipelined_requests_wait_for_output,
            check_paused_connection_of_a_peer_which_goes,
            check_free_within_callback,
            test_tls_security_hardening, check_sni_switch_adopts_verify,
            check_private_key_mode, tls_deinit);
