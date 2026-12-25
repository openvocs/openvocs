/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_io_test.c
        @author         Markus Töpfer

        @date           2024-12-20


        ------------------------------------------------------------------------
*/
#include <stdlib.h>

/* The next allocations of ov_io.c fail */
static int calloc_failures = 0;

static void *test_calloc(size_t count, size_t size) {

    if (calloc_failures > 0) {
        calloc_failures--;
        return NULL;
    }

    return calloc(count, size);
}

#define calloc(count, size) test_calloc(count, size)
#include "ov_io.c"
#undef calloc

#include <ov_test/testrun.h>

#include <ov_test/ov_test.h>

#include <openssl/ec.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>

#ifndef OV_TEST_CERT
#error "Must provide -D OV_TEST_CERT=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_KEY
#error "Must provide -D OV_TEST_CERT_KEY=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_ONE
#error "Must provide -D OV_TEST_CERT_ONE=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_ONE_KEY
#error "Must provide -D OV_TEST_CERT_ONE_KEY=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_TWO
#error "Must provide -D OV_TEST_CERT_TWO=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_TWO_KEY
#error "Must provide -D OV_TEST_CERT_TWO_KEY=value while compiling this file."
#endif

#define TEST_RUNTIME_USECS 50 * 1000

#define TEST_DOMAIN_NAME "openvocs.test"
#define TEST_DOMAIN_NAME_ONE "one.test"
#define TEST_DOMAIN_NAME_TWO "two.test"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST DIRECTORY AND CERTIFICATES
 *
 *      The test uses a directory of its own, which it creates and removes:
 *      OV_TEST_RESOURCE_DIR is shared with other tests, which leave domain
 *      configs there, so more than the three domains of this test were
 *      loaded.
 *
 *      The certificates are created by the test: the peers of the tests
 *      verify the certificate of each other, which fails with the
 *      certificates of the repository (test_cert ...) once they expired.
 *
 *      ------------------------------------------------------------------------
 */

static char test_dir[PATH_MAX] = {0};

static char domain_config_file[PATH_MAX] = {0};
static char domain_config_file_one[PATH_MAX] = {0};
static char domain_config_file_two[PATH_MAX] = {0};

static char test_cert[PATH_MAX] = {0};
static char test_cert_key[PATH_MAX] = {0};
static char test_cert_one[PATH_MAX] = {0};
static char test_cert_one_key[PATH_MAX] = {0};
static char test_cert_two[PATH_MAX] = {0};
static char test_cert_two_key[PATH_MAX] = {0};

static const char *test_resource_dir = test_dir;

/*----------------------------------------------------------------------------*/

static bool test_path(char *out, const char *name) {

    int bytes = snprintf(out, PATH_MAX, "%s/%s", test_dir, name);
    return (bytes > 0) && (bytes < PATH_MAX);
}

/*----------------------------------------------------------------------------*/

static bool write_certificate(const char *name, const char *cert_path,
                              const char *key_path) {

    /* A self signed certificate for name, valid from yesterday for a year,
     * which is its own CA. */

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

    // (the name within the certificate is const since OpenSSL 4)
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

    char san[PATH_MAX] = {0};
    snprintf(san, sizeof(san), "DNS:%.200s", name);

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

int domains_deinit(void) {

    testrun(0 != test_dir[0]);

    unlink(domain_config_file);
    unlink(domain_config_file_one);
    unlink(domain_config_file_two);

    unlink(test_cert);
    unlink(test_cert_key);
    unlink(test_cert_one);
    unlink(test_cert_one_key);
    unlink(test_cert_two);
    unlink(test_cert_two_key);

    testrun(0 == rmdir(test_dir));
    test_dir[0] = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int domains_init(void) {

    /* The test clients write to connections which the io closed: that is
     * what is tested, and no reason to end the test. */
    signal(SIGPIPE, SIG_IGN);

    const char *tmp = getenv("TMPDIR");
    if (!tmp || (0 == tmp[0]))
        tmp = "/tmp";

    int bytes = snprintf(test_dir, PATH_MAX, "%s/ov_io_test_XXXXXX", tmp);
    testrun((bytes > 0) && (bytes < PATH_MAX));
    testrun(NULL != mkdtemp(test_dir));

    /* The certificates are no domain configs: ov_domain_load reads each
     * file of the directory, and ignores what is no JSON. */

    testrun(test_path(domain_config_file, TEST_DOMAIN_NAME));
    testrun(test_path(domain_config_file_one, TEST_DOMAIN_NAME_ONE));
    testrun(test_path(domain_config_file_two, TEST_DOMAIN_NAME_TWO));

    testrun(test_path(test_cert, "openvocs.test.crt"));
    testrun(test_path(test_cert_key, "openvocs.test.key"));
    testrun(test_path(test_cert_one, "one.crt"));
    testrun(test_path(test_cert_one_key, "one.key"));
    testrun(test_path(test_cert_two, "two.crt"));
    testrun(test_path(test_cert_two_key, "two.key"));

    testrun(write_certificate(TEST_DOMAIN_NAME, test_cert, test_cert_key));
    testrun(write_certificate(TEST_DOMAIN_NAME_ONE, test_cert_one,
                              test_cert_one_key));
    testrun(write_certificate(TEST_DOMAIN_NAME_TWO, test_cert_two,
                              test_cert_two_key));

    ov_value *conf = ov_value_object();
    ov_value *cert = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE, cert));

    ov_value *val = NULL;
    val = ov_value_string(TEST_DOMAIN_NAME);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_resource_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(test_cert);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(test_cert_key);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    testrun(ov_value_json_write_file(domain_config_file, conf, false));

    val = ov_value_string(TEST_DOMAIN_NAME_ONE);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_resource_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(test_cert_one);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(test_cert_one_key);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    testrun(ov_value_json_write_file(domain_config_file_one, conf, false));

    val = ov_value_string(TEST_DOMAIN_NAME_TWO);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_resource_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(test_cert_two);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(test_cert_two_key);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    testrun(ov_value_json_write_file(domain_config_file_two, conf, false));

    conf = ov_value_free(conf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define flag_accept 0x0001
#define flag_io 0x0010
#define flag_close 0x0100
#define flag_connected 0x1000

/*----------------------------------------------------------------------------*/

typedef struct dummy_userdata {

    int flag;
    int socket;
    int listener;
    char *domain;
    ov_buffer *data;

} dummy_userdata;

/*----------------------------------------------------------------------------*/

static void dummy_userdata_clear(dummy_userdata *data) {

    data->flag = 0;
    data->socket = 0;
    data->listener = 0;
    data->domain = ov_data_pointer_free(data->domain);
    data->data = ov_buffer_free(data->data);
    return;
}

/*----------------------------------------------------------------------------*/

static bool dummy_accept(void *userdata, int listener, int socket) {

    dummy_userdata *data = (dummy_userdata *)userdata;
    data->flag = flag_accept;
    data->listener = listener;
    data->socket = socket;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool dummy_io(void *userdata, int connection, const char *domain,
                     const ov_memory_pointer buffer) {

    dummy_userdata *data = (dummy_userdata *)userdata;
    dummy_userdata_clear(data);

    data->flag = flag_io;

    data->socket = connection;
    if (domain)
        data->domain = ov_string_dup(domain);

    data->data = ov_buffer_create(buffer.length);
    ov_buffer_set(data->data, buffer.start, buffer.length);
    return true;
}

/*----------------------------------------------------------------------------*/

static void dummy_close(void *userdata, int socket) {

    dummy_userdata *data = (dummy_userdata *)userdata;
    dummy_userdata_clear(data);

    data->flag = flag_close;
    data->socket = socket;
    return;
}

/*----------------------------------------------------------------------------*/

static void dummy_connected(void *userdata, int socket) {

    dummy_userdata *data = (dummy_userdata *)userdata;
    dummy_userdata_clear(data);

    data->flag = flag_connected;
    data->socket = socket;
    return;
}

/*----------------------------------------------------------------------------*/

static int dummy_client_hello_cb(SSL *s, int *al, void *arg) {

    /*
     *      At some point @perform_ssl_client_handshake
     *      may stop with SSL_ERROR_WANT_CLIENT_HELLO_CB,
     *      so we add some dummy callback, to resume
     *      standard SSL operation.
     */
    if (!s)
        return SSL_CLIENT_HELLO_ERROR;

    if (al || arg) { /* ignored */
    };
    return SSL_CLIENT_HELLO_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static int run_client_handshake(ov_event_loop *loop, SSL *ssl, int *err,
                                int *errorcode) {

    testrun(loop);
    testrun(ssl);
    testrun(err);
    testrun(errorcode);

    int r = 0;
    int n = 0;

    bool run = true;
    while (run) {

        loop->run(loop, TEST_RUNTIME_USECS);

        n = 0;
        r = SSL_connect(ssl);

        switch (r) {

        case 1:
            /* SUCCESS */
            run = false;
            break;

        default:

            n = SSL_get_error(ssl, r);

            switch (n) {

            case SSL_ERROR_NONE:
                /* SHOULD not be returned in 0 */
                break;

            case SSL_ERROR_ZERO_RETURN:
                /* close */
                run = false;
                break;

            case SSL_ERROR_WANT_READ:
            case SSL_ERROR_WANT_WRITE:
            case SSL_ERROR_WANT_CONNECT:
            case SSL_ERROR_WANT_X509_LOOKUP:
            case SSL_ERROR_WANT_ASYNC:
            case SSL_ERROR_WANT_ASYNC_JOB:
            case SSL_ERROR_WANT_CLIENT_HELLO_CB:
                /* try async again */
                break;

            case SSL_ERROR_SYSCALL:
                /* nonrecoverable IO error */
                *errorcode = ERR_get_error();
                run = false;
                break;

            case SSL_ERROR_SSL:
                *errorcode = ERR_get_error();
                run = false;
                break;

            case SSL_ERROR_WANT_ACCEPT:
                run = false;
                break;
            }
            break;
        }

        // fprintf(stdout, "\nr %i n %i\n", r, n);
    }

    *err = n;
    return r;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_io_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io_config config = {.loop = loop};

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(0 == io->domain.size);
    testrun(NULL == ov_io_free(io));

    strncpy(config.domain.path, test_resource_dir, PATH_MAX);

    io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(3 == io->domain.size);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_free(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(3 == io->domain.size);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The peer does not see a close at once on macOS */
static bool wait_readable(int fd) {

    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    return 1 == poll(&pfd, 1, 1000);
}

/*----------------------------------------------------------------------------*/

/* Runs the loop until a callback set flag, at most a second: wakes immediately
 * on socket readiness instead of sleeping between iterations. */
static bool run_until_flag(ov_event_loop *loop, dummy_userdata *data,
                           int flag) {

    if (data->flag & flag)
        return true;

    for (size_t i = 0; i < 100; ++i) {

        ov_event_loop_run(loop, 10 * 1000);

        if (data->flag & flag)
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool run_until_accepted(ov_event_loop *loop, dummy_userdata *data) {

    return run_until_flag(loop, data, flag_accept);
}

/*----------------------------------------------------------------------------*/

int test_ov_io_open_listener(void) {

    dummy_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(3 == io->domain.size);

    // (1) check plain TCP socket

    ov_io_socket_config socket_config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "localhost"}),
        .callbacks.userdata = &data,
        .callbacks.accept = dummy_accept,
        .callbacks.io = dummy_io,
        .callbacks.close = dummy_close,
        .callbacks.connected = dummy_connected};

    int server = ov_io_open_listener(io, socket_config);
    testrun(-1 != server);

    data.flag = 0;
    int client = ov_socket_create(socket_config.socket, true, NULL);
    testrun(ov_socket_ensure_nonblocking(client));
    testrun(run_until_accepted(loop, &data));

    testrun(data.listener == server);
    int conn = data.socket;

    // check working connection

    size_t size = 1000;
    char buf[size];
    memset(buf, 0, size);

    testrun(-1 == recv(client, buf, size, 0));

    testrun(ov_io_send(
        io, conn,
        (ov_memory_pointer){.start = (uint8_t *)"test", .length = 4}));

    ssize_t bytes = -1;
    while (bytes == -1) {
        ov_event_loop_run(loop, OV_RUN_ONCE);
        bytes = recv(client, buf, size, 0);
    }

    testrun(0 == strcmp("test", buf));

    // check close conn

    testrun(ov_io_close(io, conn));
    testrun(wait_readable(client));
    testrun(0 == recv(client, buf, size, 0));

    data.flag = 0;
    client = ov_socket_create(socket_config.socket, true, NULL);
    testrun(ov_socket_ensure_nonblocking(client));
    testrun(run_until_accepted(loop, &data));

    testrun(data.listener == server);
    conn = data.socket;

    // check client close
    close(client);
    testrun(wait_readable(conn));
    testrun(0 == recv(conn, buf, size, 0));

    // (2) check TLS socket

    socket_config = (ov_io_socket_config){
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "localhost"}),
        .callbacks.userdata = &data,
        .callbacks.accept = dummy_accept,
        .callbacks.io = dummy_io,
        .callbacks.close = dummy_close,
        .callbacks.connected = dummy_connected};

    server = ov_io_open_listener(io, socket_config);
    testrun(-1 != server);

    client = ov_socket_create(socket_config.socket, true, NULL);
    testrun(ov_socket_ensure_nonblocking(client));
    ov_event_loop_run(loop, OV_RUN_ONCE);

    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    SSL *ssl = SSL_new(ctx);
    testrun(1 == SSL_set_fd(ssl, client));
    SSL_set_connect_state(ssl);
    SSL_CTX_set_client_hello_cb(ctx, dummy_client_hello_cb, NULL);

    /* start handshaking */
    int errorcode = -1;
    int err = 0;
    int r = run_client_handshake(loop, ssl, &err, &errorcode);
    testrun(r == 1);
    testrun(loop->run(loop, TEST_RUNTIME_USECS));

    // check working connection

    memset(buf, 0, size);

    testrun(-1 == SSL_read(ssl, buf, size));

    testrun(4 == SSL_write(ssl, "test", 4));

    while (!data.data) {
        ov_event_loop_run(loop, OV_RUN_ONCE);
    }

    testrun(0 == memcmp("test", data.data->start, 4));

    SSL_CTX_free(ctx);
    SSL_free(ssl);

    // (2) check certificate based access socket

    socket_config = (ov_io_socket_config){
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "localhost"}),
        .callbacks.userdata = &data,
        .callbacks.accept = dummy_accept,
        .callbacks.io = dummy_io,
        .callbacks.close = dummy_close,
        .callbacks.connected = dummy_connected};

    strncpy(socket_config.ssl.domain, TEST_DOMAIN_NAME_ONE, PATH_MAX);
    strncpy(socket_config.ssl.certificate.cert, test_cert_one, PATH_MAX);
    strncpy(socket_config.ssl.certificate.key, test_cert_one_key, PATH_MAX);
    strncpy(socket_config.ssl.ca.file, test_cert_one, PATH_MAX);
    strncpy(socket_config.ssl.ca.client_ca, test_cert_one, PATH_MAX);

    server = ov_io_open_listener(io, socket_config);
    testrun(-1 != server);

    client = ov_socket_create(socket_config.socket, true, NULL);
    testrun(ov_socket_ensure_nonblocking(client));
    ov_event_loop_run(loop, OV_RUN_ONCE);

    ctx = SSL_CTX_new(TLS_client_method());
    SSL_CTX_set_client_hello_cb(ctx, dummy_client_hello_cb, NULL);
    testrun(1 == SSL_CTX_load_verify_locations(ctx, test_cert_one, NULL));
    testrun(1 == SSL_CTX_use_certificate_file(ctx, test_cert_one,
                                              SSL_FILETYPE_PEM));
    testrun(1 == SSL_CTX_use_PrivateKey_file(ctx, test_cert_one_key,
                                             SSL_FILETYPE_PEM));
    SSL_CTX_set_mode(ctx, SSL_MODE_AUTO_RETRY);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_verify_depth(ctx, 1);
    SSL_CTX_set_mode(ctx, SSL_MODE_AUTO_RETRY);

    ssl = SSL_new(ctx);
    testrun(1 == SSL_set_fd(ssl, client));
    SSL_set_connect_state(ssl);

    errorcode = -1;
    err = 0;
    r = run_client_handshake(loop, ssl, &err, &errorcode);
    testrun(r == 1);
    testrun(loop->run(loop, TEST_RUNTIME_USECS));

    // check working connection

    memset(buf, 0, size);

    testrun(-1 == SSL_read(ssl, buf, size));

    testrun(4 == SSL_write(ssl, "test", 4));

    while (!data.data) {
        ov_event_loop_run(loop, OV_RUN_ONCE);
    }

    testrun(0 == memcmp("test", data.data->start, 4));

    SSL_CTX_free(ctx);
    SSL_free(ssl);

    dummy_userdata_clear(&data);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_open_connection(void) {

    dummy_userdata data = {0};
    dummy_userdata client_data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(3 == io->domain.size);

    // (1) check plain TCP socket

    ov_io_socket_config socket_config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "localhost"}),
        .callbacks.userdata = &data,
        .callbacks.accept = dummy_accept,
        .callbacks.io = dummy_io,
        .callbacks.close = dummy_close,
        .callbacks.connected = dummy_connected};

    int server_tcp = ov_io_open_listener(io, socket_config);
    testrun(-1 != server_tcp);

    int client_tcp = ov_io_open_connection(
        io, (ov_io_socket_config){.socket = socket_config.socket,
                                  .callbacks = socket_config.callbacks});

    ov_event_loop_run(loop, OV_RUN_ONCE);
    testrun(-1 != client_tcp);

    testrun(ov_io_close(io, client_tcp));

    // (2) check certificate based authentication

    socket_config = (ov_io_socket_config){
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "localhost"}),
        .callbacks.userdata = &data,
        .callbacks.accept = dummy_accept,
        .callbacks.io = dummy_io,
        .callbacks.close = dummy_close,
        .callbacks.connected = NULL};

    strncpy(socket_config.ssl.domain, TEST_DOMAIN_NAME_ONE, PATH_MAX);
    strncpy(socket_config.ssl.certificate.cert, test_cert_one, PATH_MAX);
    strncpy(socket_config.ssl.certificate.key, test_cert_one_key, PATH_MAX);
    strncpy(socket_config.ssl.ca.file, test_cert_one, PATH_MAX);
    strncpy(socket_config.ssl.ca.client_ca, test_cert_one, PATH_MAX);

    int server = ov_io_open_listener(io, socket_config);
    testrun(-1 != server);

    ov_io_socket_config client_config =
        (ov_io_socket_config){.auto_reconnect = true,
                              .socket = socket_config.socket,
                              .callbacks.userdata = &client_data,
                              .callbacks.accept = dummy_accept,
                              .callbacks.io = dummy_io,
                              .callbacks.close = dummy_close,
                              .callbacks.connected = dummy_connected};

    strncpy(client_config.ssl.domain, TEST_DOMAIN_NAME_ONE, PATH_MAX);
    strncpy(client_config.ssl.certificate.cert, test_cert_one, PATH_MAX);
    strncpy(client_config.ssl.certificate.key, test_cert_one_key, PATH_MAX);
    strncpy(client_config.ssl.ca.file, test_cert_one, PATH_MAX);

    int client = ov_io_open_connection(io, client_config);
    testrun(-1 != client);

    // check autoreconnect

    ov_io_close(io, server);
    testrun(run_until_flag(loop, &client_data, flag_close));

    size_t size = 1000;
    char buf[size];
    memset(buf, 0, size);

    testrun(client_data.flag == flag_close);
    testrun(client_data.socket == client);
    dummy_userdata_clear(&client_data);

    // reopen server
    server = ov_io_open_listener(io, socket_config);
    testrun(-1 != server);

    while (!(flag_connected & client_data.flag)) {

        ov_event_loop_run(loop, OV_RUN_ONCE);
    }
    client = client_data.socket;

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)client);

    // handshaking is part of the connections,
    // but done after the initial callback
    while (!conn->tls.handshaked) {
        ov_event_loop_run(loop, OV_RUN_ONCE);
    }

    testrun(ov_io_send(
        io, client,
        (ov_memory_pointer){.start = (uint8_t *)"test1234", .length = 8}));

    while (!data.data) {
        ov_event_loop_run(loop, OV_RUN_ONCE);
    }

    testrun(0 == memcmp(data.data->start, "test1234", 8));

    dummy_userdata_clear(&data);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REGRESSION TESTS
 *
 *      ------------------------------------------------------------------------
 */

typedef struct counter_userdata {

    ov_io *io;

    pthread_t thread;
    bool other_thread;

    int accepted;
    int closed;
    int connected;
    int io_calls;
    size_t bytes;

    int socket;
    bool refuse;
    bool close_in_callback;

    int json;

} counter_userdata;

/*----------------------------------------------------------------------------*/

static bool counter_accept(void *userdata, int listener, int socket) {

    UNUSED(listener);

    counter_userdata *data = (counter_userdata *)userdata;
    data->accepted++;
    data->socket = socket;
    return !data->refuse;
}

/*----------------------------------------------------------------------------*/

static bool counter_io(void *userdata, int connection, const char *domain,
                       const ov_memory_pointer buffer) {

    UNUSED(domain);

    counter_userdata *data = (counter_userdata *)userdata;
    data->io_calls++;
    data->bytes += buffer.length;
    data->socket = connection;

    if (data->close_in_callback)
        ov_io_close(data->io, connection);

    return true;
}

/*----------------------------------------------------------------------------*/

static void counter_close(void *userdata, int socket) {

    UNUSED(socket);

    counter_userdata *data = (counter_userdata *)userdata;
    data->closed++;
    return;
}

/*----------------------------------------------------------------------------*/

static void counter_connected(void *userdata, int socket) {

    counter_userdata *data = (counter_userdata *)userdata;
    data->connected++;
    data->socket = socket;

    if (!pthread_equal(pthread_self(), data->thread))
        data->other_thread = true;

    return;
}

/*----------------------------------------------------------------------------*/

static void counter_json(void *userdata, int socket, ov_value *msg) {

    counter_userdata *data = (counter_userdata *)userdata;
    data->json++;
    data->socket = socket;

    msg = ov_value_free(msg);

    if (data->close_in_callback)
        ov_io_close(data->io, socket);

    return;
}

/*----------------------------------------------------------------------------*/

static ov_io_socket_config counter_config(counter_userdata *data,
                                          ov_socket_transport type) {

    return (ov_io_socket_config){
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = type, .host = "127.0.0.1"}),
        .callbacks.userdata = data,
        .callbacks.accept = counter_accept,
        .callbacks.io = counter_io,
        .callbacks.close = counter_close,
        .callbacks.connected = counter_connected};
}

/*----------------------------------------------------------------------------*/

static void run_loop(ov_event_loop *loop, uint64_t usecs) {

    uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < usecs)
        loop->run(loop, 10 * 1000);

    return;
}

/*----------------------------------------------------------------------------*/

/* Run the loop until condition is true, for 20 seconds at most: a host busy with
 * other tests may stand still for longer than any time between two checks */
#define RUN_UNTIL(loop, condition)                                             \
    do {                                                                       \
        const uint64_t begin = ov_time_get_current_time_usecs();               \
        while (!(condition) && (ov_time_get_current_time_usecs() - begin <     \
                                20 * 1000 * 1000))                             \
            loop->run(loop, 10 * 1000);                                        \
        testrun(condition);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

/* true if the peer closed the connection of the (nonblocking) socket */
static bool peer_closed(int socket) {

    char buf[100] = {0};

    ssize_t bytes = recv(socket, buf, sizeof(buf), MSG_DONTWAIT);

    if (0 == bytes)
        return true;

    if ((bytes < 0) && (EAGAIN != errno) && (EWOULDBLOCK != errno))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

/* true if the peer closed the connection, or does so within a second: its
 * FIN MAY arrive after the close (or the timeout) on a busy host */
static bool peer_closed_wait(int socket) {

    for (size_t i = 0; i < 100; i++) {

        if (peer_closed(socket))
            return true;

        struct pollfd pfd = {.fd = socket, .events = POLLIN};
        poll(&pfd, 1, 10);
    }

    return peer_closed(socket);
}

/*----------------------------------------------------------------------------*/

static int test_initial_input_timeout(void) {

    ov_io io = {0};
    io.config.limits.timeout_usec = 100;

    Connection conn = {.io = &io, .type = OV_IO_CONNECTION,
                       .created_usec = 1000, .last_update_usec = 1000};

    struct container1 container = {.now = 1099,
        .list = ov_list_create((ov_list_config){0})};
    testrun(container.list);

    void *key = (void *)(intptr_t)42;

    testrun(check_connection_timeout(key, &conn, &container));
    testrun(NULL == ov_list_pop(container.list));

    container.now = 1100;
    testrun(check_connection_timeout(key, &conn, &container));
    testrun(key == ov_list_pop(container.list));

    container.now = 1200;
    testrun(check_connection_timeout(key, &conn, &container));
    testrun(key == ov_list_pop(container.list));

    /* An event at the socket is not enough, and the time of the last
     * event not used: one byte of the peer (or two readings of the clock
     * within connection_create which differed) ended the timeout. */

    conn.last_update_usec = 1001;
    testrun(check_connection_timeout(key, &conn, &container));
    testrun(key == ov_list_pop(container.list));

    conn.established = true;
    testrun(check_connection_timeout(key, &conn, &container));
    testrun(NULL == ov_list_pop(container.list));

    conn.established = false;
    conn.type = OV_IO_LISTENER;
    testrun(check_connection_timeout(key, &conn, &container));
    testrun(NULL == ov_list_pop(container.list));

    // clock set back
    conn.type = OV_IO_CONNECTION;
    container.now = 10;
    testrun(check_connection_timeout(key, &conn, &container));
    testrun(NULL == ov_list_pop(container.list));

    testrun(NULL == ov_list_free(container.list));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_connection_timeout(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 200, .max.timers = 100});
    testrun(loop);

    /* 2 s: the 30 connections and the handshake below are done well
     * within it, also on a host busy with other tests */
    ov_io_config config = {.loop = loop, .limits.timeout_usec = 2000 * 1000};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    // (1) TCP: each connection without input is closed, none else

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int idle[30] = {0};

    for (size_t i = 0; i < 30; i++) {

        idle[i] = ov_socket_create(tcp.socket, true, NULL);
        testrun(-1 != idle[i]);
        loop->run(loop, 1000);
    }

    int active = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != active);
    testrun(1 == send(active, "x", 1, 0));

    // (2) TLS: a peer which started its handshake, and stalls

    ov_io_socket_config tls = counter_config(&data, TLS);
    testrun(-1 != ov_io_open_listener(io, tls));

    int stalled = ov_socket_create(tls.socket, true, NULL);
    testrun(-1 != stalled);

    // header of a handshake record of 512 bytes, which never come
    testrun(5 == send(stalled, "\x16\x03\x01\x02\x00", 5, 0));

    RUN_UNTIL(loop, (31 + 1 == data.accepted) && (1 == data.io_calls));
    testrun(0 == data.closed);
    testrun(1 == data.io_calls);

    for (size_t i = 0; i < 30; i++)
        testrun(!peer_closed(idle[i]));

    testrun(!peer_closed(stalled));

    // closed between 1 and 2 times the timeout
    RUN_UNTIL(loop, 31 == data.closed);

    for (size_t i = 0; i < 30; i++) {
        testrun(peer_closed_wait(idle[i]));
        close(idle[i]);
    }

    testrun(peer_closed_wait(stalled));
    close(stalled);

    testrun(31 == data.closed);
    testrun(!peer_closed(active));
    close(active);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tls_handshake_failure(void) {

    /* The connection is closed by a failed handshake, and by the peer
     * during the handshake: its lock was unlocked after it was freed.
     * (Seen by valgrind, or by ASan if ov_base is built with it.) */

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    ov_io_socket_config tls = counter_config(&data, TLS);
    testrun(-1 != ov_io_open_listener(io, tls));

    // no TLS at all
    int client = ov_socket_create(tls.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);
    testrun(1 == data.accepted);
    testrun(1 + 1 == ov_dict_count(io->connections));

    testrun(18 == send(client, "GET / HTTP/1.0\r\n\r\n", 18, 0));
    run_loop(loop, 50 * 1000);

    testrun(1 == data.closed);
    testrun(1 == ov_dict_count(io->connections));
    testrun(peer_closed_wait(client));
    close(client);

    // closed by the peer before the handshake
    client = ov_socket_create(tls.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);
    testrun(2 == data.accepted);
    close(client);
    run_loop(loop, 50 * 1000);

    testrun(2 == data.closed);
    testrun(1 == ov_dict_count(io->connections));
    testrun(0 == data.io_calls);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A connection as accept_https creates it, but without TLS (what is sent
 * to it is sent as it is): the input is given to process_https_io as
 * tls_event does. */
static Connection *websocket_connection(ov_io *io, int *peer) {

    int sp[2] = {-1, -1};

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return NULL;

    Connection *conn = connection_create(io, sp[0], io_stream);
    if (!conn) {
        close(sp[0]);
        close(sp[1]);
        return NULL;
    }

    conn->type = OV_IO_WEBSOCKET_CONNECTION;
    strcat(conn->domain, TEST_DOMAIN_NAME);
    strcat(conn->uri, "/events");
    // (a client without Origin, as the tests send most upgrades)
    conn->https.allow_missing_origin = true;

    *peer = sp[1];
    return conn;
}

/*----------------------------------------------------------------------------*/

/* Whether the next answer at peer is a 404, which is read from it */
static bool peer_got_not_found(int peer) {

    char resp[1024] = {0};

    if (0 >= recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT))
        return false;

    return (0 == strncmp(resp, "HTTP/1.1 404", 12)) &&
           (NULL != strstr(resp, "\r\n\r\n"));
}

/*----------------------------------------------------------------------------*/

/* a masked (with a mask of 0) websocket frame, payload < 126 bytes */
static size_t websocket_frame(uint8_t *out, uint8_t first, const char *payload) {

    size_t len = strlen(payload);

    out[0] = first;
    out[1] = 0x80 | (uint8_t)len;
    memset(out + 2, 0, 4);
    memcpy(out + 6, payload, len);

    return len + 6;
}

/*----------------------------------------------------------------------------*/

static int websocket_closes = 0;
static int websocket_closed_socket = -1;

static void counter_websocket_close(void *userdata, int socket) {

    if (!userdata) return;
    websocket_closes++;
    websocket_closed_socket = socket;
}

/*----------------------------------------------------------------------------*/

static char websocket_content[100];

static bool websocket_raw(void *userdata, int socket,
                          const ov_memory_pointer content) {

    if (!userdata || (0 > socket)) return false;
    snprintf(websocket_content, sizeof(websocket_content), "%.*s",
             (int)content.length, (char *)content.start);
    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_io_set_websocket_input(void) {

    counter_userdata data = {0};
    uint8_t frame[200] = {0};
    int peer = -1;

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);
    ov_io *io = ov_io_create(config);
    testrun(io);
    data.io = io;

    testrun(!ov_io_set_websocket_input(io, TEST_DOMAIN_NAME, "/events", &data,
                                       websocket_raw));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &data, counter_json));
    testrun(!ov_io_set_websocket_input(io, TEST_DOMAIN_NAME, "/events", io,
                                       websocket_raw));
    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN_NAME, "/events", &data,
                                      websocket_raw));

    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;

    // not parsed
    size_t len = websocket_frame(frame, 0x81, "nojson");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(0 == strcmp("nojson", websocket_content));

    // fragmented
    len = websocket_frame(frame, 0x01, "{\"a\"");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(0 == strcmp("nojson", websocket_content));
    len = websocket_frame(frame, 0x80, ":1}");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(0 == strcmp("{\"a\":1}", websocket_content));
    testrun(0 == data.json);

    close(peer);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_disable_websocket_events(void) {

    int a = 0, b = 0;
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);
    ov_io *io = ov_io_create(config);
    testrun(io);

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/1", &a,
                                          counter_json));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/2", &a,
                                          counter_json));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/3", &b,
                                          counter_json));

    testrun(!ov_io_disable_websocket_events(NULL, &a));
    testrun(!ov_io_disable_websocket_events(io, NULL));
    testrun(ov_io_disable_websocket_events(io, &a));

    ov_domain *dom = ov_io_get_domain(io, TEST_DOMAIN_NAME);
    testrun(NULL == ov_dict_get(dom->event_handler.uri, "/1"));
    testrun(NULL == ov_dict_get(dom->event_handler.uri, "/2"));
    testrun(ov_dict_get(dom->event_handler.uri, "/3"));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_websocket_input(void) {

    counter_userdata data = {0};

    uint8_t frame[200] = {0};
    size_t len = 0;
    int peer = -1;

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &data, counter_json));

    // (1) a JSON message is delivered

    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;

    len = websocket_frame(frame, 0x81, "{\"a\":1}");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(1 == data.json);
    testrun(conn == connection_get(io, socket, id));

    /* (2) no JSON: the failure callback closes the connection, which was
     * used afterwards, as was the frame */

    len = websocket_frame(frame, 0x81, "nojson");
    process_https_io(io, socket, id, frame, len);
    testrun(1 == data.json);
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    close(peer);

    // (3) close frame, the owner of the events is told

    testrun(!ov_io_set_websocket_close(io, TEST_DOMAIN_NAME, "/events", io,
                                       counter_websocket_close));
    testrun(!ov_io_set_websocket_close(io, TEST_DOMAIN_NAME, "/none", &data,
                                       counter_websocket_close));
    testrun(ov_io_set_websocket_close(io, TEST_DOMAIN_NAME, "/events", &data,
                                      counter_websocket_close));
    websocket_closes = 0;

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;

    len = websocket_frame(frame, 0x88, "");
    testrun(!process_https_io(io, socket, id, frame, len));
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    testrun(1 == websocket_closes);
    testrun(socket == websocket_closed_socket);
    close(peer);

    // (4) the callback of the message closes the connection

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;

    data.close_in_callback = true;

    // two messages at once, the second one is for nobody
    len = websocket_frame(frame, 0x81, "{\"a\":2}");
    len += websocket_frame(frame + len, 0x81, "{\"a\":3}");
    process_https_io(io, socket, id, frame, len);
    testrun(2 == data.json);
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    close(peer);

    data.close_in_callback = false;

    /* (5) the start of a JSON value of a closed connection is not the
     * start of the first value of the next connection with its fd */

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;

    len = websocket_frame(frame, 0x81, "{\"a\":");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(2 == data.json);
    testrun(ov_io_close(io, socket));
    close(peer);

    int old_socket = socket;

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;

    // the lowest free fd is the one which was closed
    testrun(socket == old_socket);

    len = websocket_frame(frame, 0x81, "{\"b\":1}");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(3 == data.json);

    // (6) fragments are gathered and delivered

    len = websocket_frame(frame, 0x01, "{\"c\":");
    testrun(process_https_io(io, socket, id, frame, len));
    len = websocket_frame(frame, 0x00, "[1,2,");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(3 == data.json);
    len = websocket_frame(frame, 0x80, "3]}");
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(4 == data.json);
    testrun(conn == connection_get(io, socket, id));
    testrun(NULL == conn->websocket.fragments);

    // (7) but not without limit

    io->config.limits.max_websocket_message_bytes = 100;

    len = websocket_frame(frame, 0x01, "{\"d\":\"");
    testrun(process_https_io(io, socket, id, frame, len));

    bool closed = false;

    for (size_t i = 0; i < 10; i++) {

        len = websocket_frame(frame, 0x00, "0123456789012345678901234");

        testrun(process_https_io(io, socket, id, frame, len));
        if (conn->lingering) {
            closed = true;
            break;
        }
    }

    testrun(closed);
    // (the peer has time to read why)
    testrun(ov_io_close(io, socket));
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    close(peer);

    // (8) a frame which is never completed is not buffered without limit

    io->config.limits.max_recv_buffer_bytes = 1000;

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;

    // text frame of 60000 bytes, of which 100 bytes come at a time
    memset(frame, 'a', sizeof(frame));
    frame[0] = 0x81;
    frame[1] = 0x80 | 126;
    frame[2] = 0xea;
    frame[3] = 0x60;
    memset(frame + 4, 0, 4);

    closed = false;

    for (size_t i = 0; i < 100; i++) {

        testrun(process_https_io(io, socket, id, frame, 100));
        if (conn->lingering) {
            closed = true;
            break;
        }

        memset(frame, 'a', sizeof(frame));
    }

    testrun(closed);
    // (the peer has time to read why)
    testrun(ov_io_close(io, socket));
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    close(peer);

    // (9) a ping is answered with a pong frame

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;

    len = websocket_frame(frame, 0x89, "abc");
    testrun(process_https_io(io, socket, id, frame, len));

    uint8_t pong[100] = {0};
    testrun(5 == recv(peer, pong, sizeof(pong), MSG_DONTWAIT));
    testrun(0x8A == pong[0]);
    testrun(3 == pong[1]);
    testrun(0 == memcmp(pong + 2, "abc", 3));

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_websocket_input_many_frames(void) {

    /* Many frames within one input are taken at an offset, the rest of the
     * input is moved to its start once */

    counter_userdata data = {0};
    uint8_t frame[200] = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &data, counter_json));

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;

    size_t count = 1000;
    size_t len = websocket_frame(frame, 0x81, "{\"a\":1}");
    uint8_t *input = calloc(count + 1, len + 6);
    testrun(input);

    size_t size = 0;
    for (size_t i = 0; i < count; i++) {
        memcpy(input + size, frame, len);
        size += len;
        // an empty frame between
        memcpy(input + size, (uint8_t[]){0x81, 0x80, 0, 0, 0, 0}, 6);
        size += 6;
    }

    // and the start of one more frame
    memcpy(input + size, frame, 3);
    testrun(process_https_io(io, socket, id, input, size + 3));

    testrun(count == (size_t)data.json);
    conn = connection_get(io, socket, id);
    testrun(conn);
    testrun(0 == conn->io_data.in.offset);
    testrun(conn->io_data.in.buffer);
    testrun(3 == conn->io_data.in.buffer->length);

    // the rest of it
    testrun(process_https_io(io, socket, id, frame + 3, len - 3));
    testrun(count + 1 == (size_t)data.json);
    testrun(0 == conn->io_data.in.offset);
    testrun(!conn->io_data.in.buffer || (0 == conn->io_data.in.buffer->length));

    free(input);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_incomplete_message_timeout(void) {

    /* An accepted connection which holds the start of a message and
     * completes none within limits.incomplete_timeout_usec is closed, also
     * when it sends a byte now and then. One with whole messages is not. */

    counter_userdata data = {0};
    uint8_t frame[200] = {0};
    size_t len = 0;

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.timeout_usec = 50 * 1000,
                           .limits.incomplete_timeout_usec = 300 * 1000};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &data, counter_json));

    int peer[3] = {-1, -1, -1};
    int socket[3] = {-1, -1, -1};
    uint64_t id[3] = {0};

    for (size_t i = 0; i < 3; i++) {

        Connection *conn = websocket_connection(io, &peer[i]);
        testrun(conn);

        // as if accepted at a listener, and established
        conn->listener = 1;
        conn->established = true;

        socket[i] = conn->socket;
        id[i] = conn->id;
    }

    // (0) the start of a JSON value, nothing else, (1) the same, more later
    len = websocket_frame(frame, 0x81, "{\"a\":");
    testrun(process_https_io(io, socket[0], id[0], frame, len));
    testrun(process_https_io(io, socket[1], id[1], frame, len));

    uint64_t start = ov_time_get_current_time_usecs();

    // (as long as it takes on a host busy with other tests)
    while ((ov_time_get_current_time_usecs() - start < 700 * 1000) ||
           ((ov_time_get_current_time_usecs() - start < 20 * 1000 * 1000) &&
            ((data.json <= 10) || connection_get(io, socket[0], id[0]) ||
             connection_get(io, socket[1], id[1])))) {

        // (1) a byte of the value (a blank within it) now and then
        len = websocket_frame(frame, 0x81, " ");
        if (connection_get(io, socket[1], id[1]))
            process_https_io(io, socket[1], id[1], frame, len);

        // (2) whole values
        len = websocket_frame(frame, 0x81, "{\"b\":2}");
        testrun(process_https_io(io, socket[2], id[2], frame, len));

        run_loop(loop, 40 * 1000);
    }

    testrun(!connection_get(io, socket[0], id[0]));
    testrun(peer_closed_wait(peer[0]));

    testrun(!connection_get(io, socket[1], id[1]));
    testrun(peer_closed_wait(peer[1]));

    testrun(connection_get(io, socket[2], id[2]));
    testrun(!peer_closed(peer[2]));
    testrun(data.json > 10);

    // (3) not for a connection of a client, which was not accepted
    Connection *conn = websocket_connection(io, &peer[0]);
    testrun(conn);
    conn->established = true;
    socket[0] = conn->socket;
    id[0] = conn->id;

    len = websocket_frame(frame, 0x81, "[1,");
    testrun(process_https_io(io, socket[0], id[0], frame, len));

    run_loop(loop, 500 * 1000);
    testrun(connection_get(io, socket[0], id[0]));

    for (size_t i = 0; i < 3; i++)
        close(peer[i]);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* There is no limit for one peer (fail2ban of the professional edition bans
 * it): more than the 64 of former versions, all of one address. */
int test_no_limit_per_ip(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 200, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

#define CLIENTS 80
    int client[CLIENTS] = {0};

    for (size_t i = 0; i < CLIENTS; i++) {

        client[i] = ov_socket_create(tcp.socket, true, NULL);
        testrun(-1 != client[i]);
        run_loop(loop, 5 * 1000);
    }

    RUN_UNTIL(loop, CLIENTS == data.accepted);
    testrun(CLIENTS == io->accepted_connections);
    testrun(CLIENTS == ip_bucket_count(io, "127.0.0.1"));

    for (size_t i = 0; i < CLIENTS; i++)
        testrun(!peer_closed(client[i]));

    for (size_t i = 0; i < CLIENTS; i++)
        close(client[i]);
#undef CLIENTS

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_max_connections_global(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.max_connections = 2};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int client[4] = {-1, -1, -1, -1};
    for (size_t i = 0; i < 4; i++) {
        client[i] = ov_socket_create(tcp.socket, true, NULL);
        testrun(-1 != client[i]);
        run_loop(loop, 20 * 1000);
    }

    // Only 2 accepted: all of them are of one peer, which gets none of its own
    testrun(2 == data.accepted);
    testrun(2 == io->accepted_connections);
    testrun(!peer_closed(client[0]));
    testrun(!peer_closed(client[1]));
    testrun(peer_closed_wait(client[2]));
    testrun(peer_closed_wait(client[3]));
    close(client[2]);
    close(client[3]);

    // Closing one frees a global slot and decrements the counter
    close(client[0]);
    run_loop(loop, 50 * 1000);
    testrun(1 == io->accepted_connections);

    client[0] = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client[0]);
    run_loop(loop, 50 * 1000);
    testrun(3 == data.accepted);
    testrun(2 == io->accepted_connections);
    testrun(!peer_closed(client[0]));

    close(client[0]);
    close(client[1]);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool move_to_bucket(const void *key, void *val, void *data) {

    if (!key)
        return true;

    Connection *conn = (Connection *)val;
    if (!conn->counted_ip)
        return true;

    ip_bucket_dec(conn->io, conn->ip_bucket);
    snprintf(conn->ip_bucket, sizeof(conn->ip_bucket), "%s", (char *)data);
    testrun(ip_bucket_inc(conn->io, conn->ip_bucket));
    return true;
}

/*----------------------------------------------------------------------------*/

static bool authenticate_accepted(const void *key, void *val, void *data) {

    (void)data;
    if (!key)
        return true;

    Connection *conn = (Connection *)val;
    if (-1 == conn->listener)
        return true;

    // the wrong id is refused
    testrun(!ov_io_set_authenticated(conn->io, conn->socket, conn->id + 1, true));
    testrun(!conn->authenticated);
    testrun(ov_io_set_authenticated(conn->io, conn->socket, conn->id, true));
    testrun(conn->authenticated);
    return true;
}

/*----------------------------------------------------------------------------*/

static int test_max_connections_evict(void) {

    /* All connections taken by one peer: a new peer gets one of them,
     * the peer with all of them the same is refused */

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.max_connections = 3};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int client[3] = {-1, -1, -1};
    for (size_t i = 0; i < 3; i++) {
        client[i] = ov_socket_create(tcp.socket, true, NULL);
        testrun(-1 != client[i]);
        run_loop(loop, 20 * 1000);
    }
    testrun(3 == io->accepted_connections);

    // the 3 connections are of another peer (all of the test are local)
    ov_dict_for_each(io->connections, "198.51.100.1", move_to_bucket);
    testrun(3 == ip_bucket_count(io, "198.51.100.1"));
    testrun(0 == ip_bucket_count(io, "127.0.0.1"));

    int fresh = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != fresh);
    run_loop(loop, 50 * 1000);

    testrun(4 == data.accepted);
    testrun(3 == io->accepted_connections);
    testrun(2 == ip_bucket_count(io, "198.51.100.1"));
    testrun(1 == ip_bucket_count(io, "127.0.0.1"));
    testrun(!peer_closed(fresh));

    size_t closed = 0;
    for (size_t i = 0; i < 3; i++) {
        if (peer_closed_wait(client[i]))
            closed++;
    }
    testrun(1 == closed);

    // 2 against 1 (2 then): no connection of the other one is taken
    testrun(!evict_for_peer(io, "127.0.0.1", NULL));
    testrun(3 == io->accepted_connections);

    /* A connection of a peer which logged in is not taken: the 2 of the
     * busiest one would be, for a new peer, both logged in they are not */
    testrun(!ov_io_set_authenticated(NULL, fresh, 0, true));
    ov_dict_for_each(io->connections, NULL, authenticate_accepted);
    testrun(!evict_for_peer(io, "203.0.113.1", NULL));
    testrun(3 == io->accepted_connections);

    for (size_t i = 0; i < 3; i++)
        close(client[i]);
    close(fresh);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool move_to_own_64(const void *key, void *val, void *data) {

    if (!key)
        return true;

    Connection *conn = (Connection *)val;
    if (!conn->counted_ip)
        return true;

    size_t *n = (size_t *)data;
    ip_bucket_dec(conn->io, conn->ip_bucket);
    snprintf(conn->ip_bucket, sizeof(conn->ip_bucket), "2001:db8:1:%zx::/64",
             (*n)++);
    snprintf(conn->net_bucket, sizeof(conn->net_bucket),
             "net:2001:db8:1::/48");
    testrun(ip_bucket_inc(conn->io, conn->ip_bucket));
    testrun(ip_bucket_inc(conn->io, conn->net_bucket));
    return true;
}

/*----------------------------------------------------------------------------*/

static int test_max_connections_evict_net(void) {

    /* One connection of each /64 of a /48: each /64 has one only, the /48
     * all of them, and gives one up for a new peer */

    struct sockaddr_storage sa = {0};
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    in6->sin6_family = AF_INET6;
    testrun(1 == inet_pton(AF_INET6, "2001:db8:1:2:3:4:5:6", &in6->sin6_addr));
    char net[64] = {0};
    testrun(peer_net_bucket(&sa, net, sizeof(net)));
    testrun(0 == strcmp("net:2001:db8:1::/48", net));
    testrun(1 == inet_pton(AF_INET6, "::ffff:192.0.2.1", &in6->sin6_addr));
    testrun(peer_net_bucket(&sa, net, sizeof(net)));
    testrun(0 == net[0]);

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.max_connections = 3};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int client[3] = {-1, -1, -1};
    for (size_t i = 0; i < 3; i++) {
        client[i] = ov_socket_create(tcp.socket, true, NULL);
        testrun(-1 != client[i]);
        run_loop(loop, 20 * 1000);
    }
    testrun(3 == io->accepted_connections);

    size_t n = 0;
    ov_dict_for_each(io->connections, &n, move_to_own_64);
    testrun(3 == ip_bucket_count(io, "net:2001:db8:1::/48"));

    // a /64 of another /48 gets one of them
    testrun(evict_for_peer(io, "2001:db8:2:1::/64", "net:2001:db8:2::/48"));
    testrun(2 == io->accepted_connections);
    testrun(2 == ip_bucket_count(io, "net:2001:db8:1::/48"));

    // another /64 of the same /48 does not
    testrun(!evict_for_peer(io, "2001:db8:1:ff::/64", "net:2001:db8:1::/48"));

    for (size_t i = 0; i < 3; i++)
        close(client[i]);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool authenticate_first(const void *key, void *val, void *data) {

    if (!key)
        return true;

    Connection *conn = (Connection *)val;
    bool *done = (bool *)data;

    if (-1 == conn->listener) {
        testrun(!ov_io_is_accepted(conn->io, conn->socket, 0));
        return true;
    }

    testrun(ov_io_is_accepted(conn->io, conn->socket, 0));
    testrun(ov_io_is_accepted(conn->io, conn->socket, conn->id));
    testrun(!ov_io_is_accepted(conn->io, conn->socket, conn->id + 1));
    testrun(!ov_io_is_accepted(NULL, conn->socket, 0));

    if (*done)
        return true;

    testrun(ov_io_set_authenticated(conn->io, conn->socket, conn->id, true));
    *done = true;
    return true;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    size_t count;
    ov_io_peer_event event[16];
    char host[16][OV_HOST_NAME_MAX];

} peer_events;

static void record_peer(void *userdata, const ov_io_peer_event *event) {

    peer_events *self = userdata;
    if (self->count >= 16) return;

    self->event[self->count] = *event;
    snprintf(self->host[self->count], OV_HOST_NAME_MAX, "%s", event->host);
    self->event[self->count].host = self->host[self->count];
    self->count++;
}

static void other_peer(void *userdata, const ov_io_peer_event *event) {

    (void)userdata;
    (void)event;
}

static int test_peer_events(void) {

    testrun(0 == strcmp("none", ov_io_peer_reason_name(OV_IO_PEER_REASON_NONE)));
    testrun(0 == strcmp("too_large",
                        ov_io_peer_reason_name(OV_IO_PEER_REASON_TOO_LARGE)));
    testrun(0 == strcmp("tls", ov_io_peer_reason_name(OV_IO_PEER_REASON_TLS)));

    counter_userdata data = {0};
    peer_events peers = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.timeout_usec = 1000 * 1000,
                           .limits.auth_timeout_usec = 2000 * 1000,
                           .limits.max_connections_per_ip = 1};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    // OV_IO_PEER_SUBSCRIBERS_MAX of them
    testrun(!ov_io_subscribe_peers(NULL, &peers, record_peer));
    testrun(!ov_io_subscribe_peers(io, &peers, NULL));
    testrun(ov_io_subscribe_peers(io, &peers, record_peer));
    for (int i = 1; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++)
        testrun(ov_io_subscribe_peers(io, &data + i, other_peer));
    testrun(!ov_io_subscribe_peers(io, &data, other_peer));
    for (int i = 1; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++)
        testrun(ov_io_unsubscribe_peers(io, &data + i, other_peer));
    testrun(!ov_io_unsubscribe_peers(io, &data, other_peer));

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    // accepted
    int first = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != first);
    testrun(1 == send(first, "x", 1, 0));
    RUN_UNTIL(loop, 1 == peers.count);
    testrun(OV_IO_PEER_ACCEPTED == peers.event[0].type);
    testrun(OV_IO_PEER_REASON_NONE == peers.event[0].reason);
    testrun(0 == strcmp("127.0.0.1", peers.event[0].host));
    testrun(0 != peers.event[0].port);
    testrun(-1 != peers.event[0].socket);

    // refused: one of the address is there
    int second = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != second);
    RUN_UNTIL(loop, 2 == peers.count);
    testrun(peer_closed_wait(second));
    close(second);
    testrun(OV_IO_PEER_REFUSED == peers.event[1].type);
    testrun(OV_IO_PEER_REASON_IP_LIMIT == peers.event[1].reason);
    testrun(-1 == peers.event[1].socket);
    testrun(0 == strcmp("127.0.0.1", peers.event[1].host));

    // closed: not logged in in time
    RUN_UNTIL(loop, 3 == peers.count);
    testrun(peer_closed_wait(first));
    close(first);
    testrun(OV_IO_PEER_CLOSED == peers.event[2].type);
    testrun(OV_IO_PEER_REASON_AUTH_TIMEOUT == peers.event[2].reason);
    testrun(!peers.event[2].authenticated);
    testrun(peers.event[2].duration_usec >= 2000 * 1000);

    // closed by the peer: no reason of the io
    first = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != first);
    testrun(1 == send(first, "x", 1, 0));
    RUN_UNTIL(loop, 4 == peers.count);
    testrun(OV_IO_PEER_ACCEPTED == peers.event[3].type);
    close(first);
    RUN_UNTIL(loop, 5 == peers.count);
    testrun(OV_IO_PEER_CLOSED == peers.event[4].type);
    testrun(OV_IO_PEER_REASON_NONE == peers.event[4].reason);

    // nothing told once unsubscribed
    testrun(ov_io_unsubscribe_peers(io, &peers, record_peer));
    first = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != first);
    run_loop(loop, 50 * 1000);
    close(first);
    run_loop(loop, 50 * 1000);
    testrun(5 == peers.count);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_auth_timeout(void) {

    /* limits.auth_timeout_usec: a connection not authenticated in time is
     * closed, an authenticated one stays */

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.timeout_usec = 1000 * 1000,
                           .limits.auth_timeout_usec = 2000 * 1000};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int logged_in = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != logged_in);
    testrun(1 == send(logged_in, "x", 1, 0));
    RUN_UNTIL(loop, (1 == data.accepted) && (1 == data.io_calls));

    bool done = false;
    ov_dict_for_each(io->connections, &done, authenticate_first);
    testrun(done);

    int anonymous = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != anonymous);
    testrun(1 == send(anonymous, "x", 1, 0));
    RUN_UNTIL(loop, 2 == data.accepted);

    // established both, the one not authenticated is closed in time
    for (size_t i = 0; (i < 200) && !peer_closed(anonymous); i++) {
        testrun(1 == send(logged_in, "y", 1, 0));
        run_loop(loop, 100 * 1000);
    }

    testrun(peer_closed_wait(anonymous));
    testrun(!peer_closed(logged_in));

    close(anonymous);
    close(logged_in);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_poll(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int client = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);
    testrun(1 == data.accepted);
    int conn = data.socket;

    testrun(!ov_io_poll(NULL, conn, 1000));
    testrun(!ov_io_poll(io, 9999, 1000));
    testrun(!ov_io_poll(io, -1, 1000));

    // nothing to do
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(ov_io_poll(io, conn, 20 * 1000));
    testrun(ov_time_get_current_time_usecs() - start >= 15 * 1000);

    // sent without the loop
    testrun(ov_io_send(io, conn,
                       (ov_memory_pointer){.start = (uint8_t *)"XY",
                                           .length = 2}));
    testrun(ov_io_poll(io, conn, 1000 * 1000));

    char small[10] = {0};
    testrun(2 == recv(client, small, sizeof(small), 0));
    testrun(0 == strcmp("XY", small));

    // and received
    size_t before = data.bytes;
    testrun(3 == send(client, "abc", 3, 0));
    testrun(ov_io_poll(io, conn, 1000 * 1000));
    testrun(3 == data.bytes - before);

    // the peer is gone
    close(client);
    for (size_t i = 0; (i < 10) && ov_io_poll(io, conn, 10 * 1000); i++);
    testrun(!ov_io_poll(io, conn, 1000));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_send(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    int client = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);
    testrun(1 == data.accepted);
    int conn = data.socket;

    // (1) one byte is sent once

    testrun(ov_io_send(io, conn,
                       (ov_memory_pointer){.start = (uint8_t *)"X",
                                           .length = 1}));
    run_loop(loop, 50 * 1000);

    char small[10] = {0};
    testrun(1 == recv(client, small, sizeof(small), MSG_DONTWAIT));
    testrun('X' == small[0]);

    // nothing is nothing
    testrun(ov_io_send(io, conn, (ov_memory_pointer){0}));

    /* (2) the peer reads later than the io sends: each byte arrives, in
     * order. The rest of a buffer which the socket took a part of was
     * dropped. */

    const size_t msg_size = 60000;
    const size_t messages = 200;

    uint8_t *msg = calloc(1, msg_size);
    testrun(msg);

    uint32_t counter = 0;

    for (size_t i = 0; i < messages; i++) {

        for (size_t k = 0; k + 4 <= msg_size; k += 4) {
            memcpy(msg + k, &counter, 4);
            counter++;
        }

        testrun(ov_io_send(
            io, conn, (ov_memory_pointer){.start = msg, .length = msg_size}));
    }

    const size_t total = messages * msg_size;
    size_t received = 0;

    uint8_t *in = calloc(1, total);
    testrun(in);

    for (size_t i = 0; (i < 5000) && (received < total); i++) {

        loop->run(loop, 1000);

        ssize_t bytes =
            recv(client, in + received, total - received, MSG_DONTWAIT);

        if (bytes > 0)
            received += (size_t)bytes;
    }

    testrun(received == total);

    bool in_order = true;

    for (uint32_t k = 0; k < total / 4; k++) {

        uint32_t value = 0;
        memcpy(&value, in + (size_t)k * 4, 4);

        if (value != k) {
            in_order = false;
            break;
        }
    }

    testrun(in_order);

    msg = ov_data_pointer_free(msg);
    in = ov_data_pointer_free(in);

    Connection *c = ov_dict_get(io->connections, (void *)(intptr_t)conn);
    testrun(c);
    testrun(0 == c->io_data.out.bytes);
    testrun(!c->io_data.out_enabled);

    /* (3) the peer does not read at all: the queue is limited, the
     * connection is closed - but not within ov_io_send */

    io->config.limits.max_send_queue_bytes = 1024 * 1024;

    msg = calloc(1, msg_size);
    testrun(msg);

    bool refused = false;

    for (size_t i = 0; i < 10000; i++) {

        if (!ov_io_send(io, conn,
                        (ov_memory_pointer){.start = msg,
                                            .length = msg_size})) {
            refused = true;
            break;
        }
    }

    testrun(refused);

    // still there, the caller of ov_io_send was not called back
    testrun(0 == data.closed);
    testrun(c == ov_dict_get(io->connections, (void *)(intptr_t)conn));
    testrun(c->closing);

    // and refused from here on
    testrun(!ov_io_send(io, conn,
                        (ov_memory_pointer){.start = msg, .length = 1}));

    run_loop(loop, 50 * 1000);

    testrun(1 == data.closed);
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)conn));

    msg = ov_data_pointer_free(msg);
    close(client);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static SSL *tls_client(ov_event_loop *loop, ov_socket_configuration socket,
                       const char *ca, const char *cert, const char *key,
                       const char *sni, SSL_CTX **ctx_out, int *fd_out) {

    int client = ov_socket_create(socket, true, NULL);
    if (-1 == client)
        return NULL;

    /* A client socket which stays blocking blocks in the handshake for
     * good: the server is run by this thread, between the steps of the
     * client. */
    if (!ov_socket_ensure_nonblocking(client)) {
        close(client);
        return NULL;
    }

    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());

    if (ca) {
        if (1 != SSL_CTX_load_verify_locations(ctx, ca, NULL))
            return NULL;
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    }

    if (cert) {

        if (1 != SSL_CTX_use_certificate_file(ctx, cert, SSL_FILETYPE_PEM))
            return NULL;
        if (1 != SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM))
            return NULL;
    }

    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, client);
    SSL_set_connect_state(ssl);

    if (sni)
        SSL_set_tlsext_host_name(ssl, sni);

    int err = 0;
    int errorcode = 0;

    run_client_handshake(loop, ssl, &err, &errorcode);

    *ctx_out = ctx;
    *fd_out = client;
    return ssl;
}

/*----------------------------------------------------------------------------*/

int test_tls_client_certificate(void) {

    counter_userdata data = {0};

    char buf[100] = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    /* A TLS listener without certificate and without domains has nothing
     * to do a handshake with, it crashed with its first connection. */

    ov_io_socket_config tls = counter_config(&data, TLS);
    testrun(-1 == ov_io_open_listener(io, tls));

    strncpy(tls.ssl.domain, TEST_DOMAIN_NAME_ONE, PATH_MAX - 1);
    strncpy(tls.ssl.certificate.cert, test_cert_one, PATH_MAX - 1);
    strncpy(tls.ssl.certificate.key, test_cert_one_key, PATH_MAX - 1);
    strncpy(tls.ssl.ca.file, test_cert_one, PATH_MAX - 1);

    // the clients are to present a certificate of two
    strncpy(tls.ssl.ca.client_ca, test_cert_two, PATH_MAX - 1);

    testrun(-1 != ov_io_open_listener(io, tls));

    SSL_CTX *ctx = NULL;
    int fd = -1;

    // (1) without certificate: nothing of the client reaches the callback

    SSL *ssl = tls_client(loop, tls.socket, test_cert_one, NULL, NULL,
                          TEST_DOMAIN_NAME_ONE, &ctx, &fd);
    testrun(ssl);

    SSL_write(ssl, "test", 4);
    run_loop(loop, 100 * 1000);

    testrun(1 == data.accepted);
    testrun(0 == data.io_calls);
    testrun(1 == data.closed);
    testrun(1 == ov_dict_count(io->connections));

    testrun(0 >= SSL_read(ssl, buf, sizeof(buf)));

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);

    // (2) with a certificate of some other CA: the same

    ssl = tls_client(loop, tls.socket, test_cert_one, test_cert, test_cert_key,
                     TEST_DOMAIN_NAME_ONE, &ctx, &fd);
    testrun(ssl);

    SSL_write(ssl, "test", 4);
    run_loop(loop, 100 * 1000);

    testrun(2 == data.accepted);
    testrun(0 == data.io_calls);
    testrun(2 == data.closed);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);

    // (3) with the certificate

    ssl = tls_client(loop, tls.socket, test_cert_one, test_cert_two,
                     test_cert_two_key, TEST_DOMAIN_NAME_ONE, &ctx, &fd);
    testrun(ssl);

    testrun(4 == SSL_write(ssl, "test", 4));
    run_loop(loop, 100 * 1000);

    testrun(3 == data.accepted);
    testrun(1 == data.io_calls);
    testrun(4 == data.bytes);
    testrun(2 == data.closed);

    // authenticated by it: never closed for being idle
    size_t verified = 0;
    for (int i = 0; i < 1024; i++) {
        Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)i);
        if (conn && (-1 != conn->listener) && conn->tls.peer_verified)
            verified++;
    }
    testrun(1 == verified);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);

    // (4) the name of the listener is the name, not a name it starts with

    ssl = tls_client(loop, tls.socket, test_cert_one, test_cert_two,
                     test_cert_two_key, "one", &ctx, &fd);
    testrun(ssl);

    SSL_write(ssl, "test", 4);
    run_loop(loop, 100 * 1000);

    testrun(1 == data.io_calls);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Connect a TLS client of the io and say if its handshake was done.
 * Sends "test" over the connection if it was. */
static bool tls_client_connects(ov_io *io, ov_event_loop *loop,
                                ov_io_socket_config client) {

    int socket = ov_io_open_connection(io, client);
    if (-1 == socket)
        return false;

    run_loop(loop, 300 * 1000);

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);

    if (!conn || !conn->tls.handshaked) {
        ov_io_close(io, socket);
        return false;
    }

    if (ov_pqc_is_supported()) {
        if (0 != strcmp("TLSv1.3", SSL_get_version(conn->tls.ssl)) ||
            0 != strcmp("TLS_AES_256_GCM_SHA384",
                        SSL_get_cipher_name(conn->tls.ssl)) ||
            !ov_pqc_is_group_pqc(
                ov_pqc_get_negotiated_group_name(conn->tls.ssl))) {
            ov_io_close(io, socket);
            return false;
        }
    }

    ov_io_send(io, socket,
               (ov_memory_pointer){.start = (uint8_t *)"test", .length = 4});

    run_loop(loop, 200 * 1000);
    return true;
}

/*----------------------------------------------------------------------------*/

int test_tls_client_verifies_peer_name(void) {

    /* A client accepted each certificate of its CA, whatever name it was
     * for. The certificate has to be one for the name the client connects
     * to: ssl.domain, or the host of the socket. */

    counter_userdata data = {0};
    counter_userdata client_data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));

    /* A listener which answers as "two.test", but with the certificate
     * of "one.test" */

    ov_io_socket_config tls = counter_config(&data, TLS);
    strncpy(tls.ssl.domain, TEST_DOMAIN_NAME_TWO, PATH_MAX - 1);
    strncpy(tls.ssl.certificate.cert, test_cert_one, PATH_MAX - 1);
    strncpy(tls.ssl.certificate.key, test_cert_one_key, PATH_MAX - 1);
    strncpy(tls.ssl.ca.file, test_cert_one, PATH_MAX - 1);

    testrun(-1 != ov_io_open_listener(io, tls));

    // (1) the client wants "two.test": the certificate is of its CA, but
    //     for another name

    ov_io_socket_config client = counter_config(&client_data, TLS);
    client.socket = tls.socket;
    strncpy(client.ssl.ca.file, test_cert_one, PATH_MAX - 1);
    strncpy(client.ssl.domain, TEST_DOMAIN_NAME_TWO, PATH_MAX - 1);

    testrun(!tls_client_connects(io, loop, client));
    testrun(0 == data.io_calls);

    testrun(NULL == ov_io_free(io));

    /* A listener which answers as "one.test" with its certificate */

    data = (counter_userdata){0};

    io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));

    tls = counter_config(&data, TLS);
    strncpy(tls.ssl.domain, TEST_DOMAIN_NAME_ONE, PATH_MAX - 1);
    strncpy(tls.ssl.certificate.cert, test_cert_one, PATH_MAX - 1);
    strncpy(tls.ssl.certificate.key, test_cert_one_key, PATH_MAX - 1);
    strncpy(tls.ssl.ca.file, test_cert_one, PATH_MAX - 1);
    testrun(-1 != ov_io_open_listener(io, tls));

    // (2) without domain the host of the socket is the name: 127.0.0.1 is
    //     not within the certificate

    client = counter_config(&client_data, TLS);
    client.socket = tls.socket;
    strncpy(client.ssl.ca.file, test_cert_one, PATH_MAX - 1);

    testrun(!tls_client_connects(io, loop, client));
    testrun(0 == data.io_calls);

    // (3) the name of the certificate: connected, data arrives

    strncpy(client.ssl.domain, TEST_DOMAIN_NAME_ONE, PATH_MAX - 1);

    testrun(tls_client_connects(io, loop, client));
    testrun(1 == data.io_calls);
    testrun(4 == data.bytes);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tls_read_pending(void) {

    /* A TLS record holds up to 16384 bytes, which is more than is read at
     * once: the rest was delivered when the peer sent something else. */

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    ov_io_socket_config tls = counter_config(&data, TLS);
    testrun(-1 != ov_io_open_listener(io, tls));

    SSL_CTX *ctx = NULL;
    int fd = -1;

    SSL *ssl = tls_client(loop, tls.socket, NULL, NULL, NULL, TEST_DOMAIN_NAME,
                          &ctx, &fd);
    testrun(ssl);

    char *record = calloc(1, 16384);
    testrun(record);

    testrun(16384 == SSL_write(ssl, record, 16384));
    run_loop(loop, 100 * 1000);

    testrun(16384 == data.bytes);
    testrun(2 == data.io_calls);

    // (2) the callback closes the connection between two reads

    data.close_in_callback = true;
    data.io = io;

    testrun(16384 == SSL_write(ssl, record, 16384));
    run_loop(loop, 100 * 1000);

    testrun(3 == data.io_calls);
    testrun(1 == data.closed);
    testrun(1 == ov_dict_count(io->connections));

    record = ov_data_pointer_free(record);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_accept(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    ov_io_socket_config tcp = counter_config(&data, TCP);
    int listener = ov_io_open_listener(io, tcp);
    testrun(-1 != listener);

    // (1) refused by the accept callback: closed, the fd was left open

    data.refuse = true;

    int client = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);

    testrun(1 == data.accepted);
    testrun(1 == ov_dict_count(io->connections));
    testrun(peer_closed_wait(client));
    close(client);

    // (2) accepted, and closed with its listener

    data.refuse = false;

    client = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);

    testrun(2 == data.accepted);
    testrun(2 == ov_dict_count(io->connections));
    testrun(!peer_closed(client));

    // (the list of its connections was not freed)
    testrun(close_listener(io, listener));

    testrun(0 == ov_dict_count(io->connections));
    testrun(peer_closed_wait(client));
    close(client);

    // (3) a connection accepted at a listener is never reconnected

    tcp = counter_config(&data, TCP);
    tcp.auto_reconnect = true;
    listener = ov_io_open_listener(io, tcp);
    testrun(-1 != listener);

    client = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client);
    run_loop(loop, 50 * 1000);
    testrun(3 == data.accepted);
    close(client);
    run_loop(loop, 50 * 1000);

    testrun(ov_io_close(io, listener));
    testrun(ov_list_is_empty(io->reconnects.list));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_open_connection_thread(void) {

    counter_userdata server = {0};
    counter_userdata client = {.thread = pthread_self()};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.reconnect_interval_usec = 100 * 1000};

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    ov_io_socket_config listener_config = counter_config(&server, TCP);

    ov_io_socket_config client_config = counter_config(&client, TCP);
    client_config.socket = listener_config.socket;
    client_config.auto_reconnect = true;

    /* (1) nobody listens: -1, the connection is opened later on. The
     * connected callback is called by the thread of the loop, as the
     * connection is created by it: both were done by a thread of the
     * pool, which used the connections of the io without lock. */

    testrun(-1 == ov_io_open_connection(io, client_config));
    testrun(0 == client.connected);

    run_loop(loop, 300 * 1000);
    testrun(0 == client.connected);

    int listener = ov_io_open_listener(io, listener_config);
    testrun(-1 != listener);

    for (size_t i = 0; (i < 500) && (0 == client.connected); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == client.connected);
    testrun(!client.other_thread);
    testrun(ov_dict_get(io->connections, (void *)(intptr_t)client.socket));

    run_loop(loop, 50 * 1000);
    testrun(1 == server.accepted);

    // closed for good
    Connection *conn =
        ov_dict_get(io->connections, (void *)(intptr_t)client.socket);
    conn->config.auto_reconnect = false;
    testrun(ov_io_close(io, client.socket));
    testrun(1 == client.closed);

    /* (2) somebody listens: the socket is returned, the connected callback
     * is called by the loop and not within ov_io_open_connection */

    client_config.auto_reconnect = false;

    int socket = ov_io_open_connection(io, client_config);
    testrun(-1 != socket);
    testrun(1 == client.connected);
    testrun(ov_dict_get(io->connections, (void *)(intptr_t)socket));

    run_loop(loop, 50 * 1000);

    testrun(2 == client.connected);
    testrun(socket == client.socket);
    testrun(!client.other_thread);
    testrun(2 == server.accepted);

    // an outgoing TCP connection is not subject of the timeout
    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn->established);

    // (3) closed before the loop ran: no connected callback

    socket = ov_io_open_connection(io, client_config);
    testrun(-1 != socket);
    testrun(ov_io_close(io, socket));
    testrun(2 == client.closed);

    run_loop(loop, 50 * 1000);
    testrun(2 == client.connected);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_close_userdata_cancels_reconnect_in_flight(void) {

    /* ov_io_close_userdata did not reach a reconnect a thread was busy
     * with: the connection was created once the thread was done, and its
     * callbacks used the userdata which was closed (and freed). */

    counter_userdata server = {0};
    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    // the reconnects are run by the test, not by the timer
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 3600000000});
    testrun(ov_io_cast(io));

    ov_io_socket_config tcp = counter_config(&server, TCP);
    int listener = ov_io_open_listener(io, tcp);
    testrun(-1 != listener);

    ov_io_socket_config client = counter_config(&data, TCP);
    client.socket = tcp.socket;
    client.auto_reconnect = true;

    // (1) not closed: the reconnect becomes a connection

    testrun(queue_reconnect(io, &client));

    ov_thread_message *msg = thread_message_reconnect(io);
    testrun(msg);
    testrun(1 == atomic_load(&io->reconnects.in_flight));
    testrun(ov_list_is_empty(io->reconnects.list));

    testrun(handle_in_thread(io->tloop, msg));
    run_loop(loop, 100 * 1000);

    testrun(1 == data.connected);
    testrun(1 == server.accepted);
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(3 == ov_dict_count(io->connections));

    // closed with its userdata, nothing is queued by the close
    testrun(1 == ov_io_close_userdata(io, &data));
    testrun(ov_list_is_empty(io->reconnects.list));
    run_loop(loop, 50 * 1000);
    testrun(1 == ov_dict_count(io->connections));

    // (2) closed while the thread is connecting: no connection

    data = (counter_userdata){0};
    server = (counter_userdata){0};

    testrun(queue_reconnect(io, &client));
    msg = thread_message_reconnect(io);
    testrun(msg);

    testrun(io->reconnects.flights && !io->reconnects.flights->next);
    testrun(!atomic_load(&io->reconnects.flights->cancelled));
    testrun(0 == ov_io_close_userdata(io, &data));
    testrun(atomic_load(&io->reconnects.flights->cancelled));

    testrun(handle_in_thread(io->tloop, msg));
    run_loop(loop, 100 * 1000);

    testrun(0 == data.connected);
    testrun(0 == data.io_calls);
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(ov_list_is_empty(io->reconnects.list));

    // (the socket of the thread was closed, the peer dropped it)
    testrun(1 == ov_dict_count(io->connections));

    // (3) closed while the thread fails to connect: not tried again

    testrun(close_listener(io, listener));
    testrun(0 == ov_dict_count(io->connections));

    testrun(queue_reconnect(io, &client));
    msg = thread_message_reconnect(io);
    testrun(msg);

    // nothing was in flight: the former cancellation is gone
    testrun(io->reconnects.flights && !io->reconnects.flights->next);
    testrun(!atomic_load(&io->reconnects.flights->cancelled));

    testrun(0 == ov_io_close_userdata(io, &data));
    testrun(handle_in_thread(io->tloop, msg));

    testrun(ov_list_is_empty(io->reconnects.list));
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    // (4) the same userdata used again after the close is not cancelled

    testrun(queue_reconnect(io, &client));
    msg = thread_message_reconnect(io);
    testrun(msg);
    testrun(handle_in_thread(io->tloop, msg));

    // failed, to be tried again
    testrun(1 == ov_list_count(io->reconnects.list));
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The userdata of an auto_reconnect client torn down within its own close
 * callback: nothing was found, and the reconnect queued afterwards used the
 * userdata freed. */
enum teardown_mode {
    TEARDOWN_USERDATA,
    TEARDOWN_PERMANENT,
    TEARDOWN_CONNECT_AGAIN,
    TEARDOWN_IO
};

struct teardown {

    ov_io *io;
    enum teardown_mode mode;
    ov_io_socket_config config;
};

static int teardown_closes = 0;
static int teardown_connected = 0;
static ssize_t teardown_result = 0;

static void teardown_close(void *userdata, int socket) {

    struct teardown *self = userdata;
    teardown_closes++;

    switch (self->mode) {

    case TEARDOWN_USERDATA:
        teardown_result = ov_io_close_userdata(self->io, self);
        break;

    case TEARDOWN_PERMANENT:
        teardown_result = ov_io_close_permanent(self->io, socket);
        // (there is no other one of this socket)
        if (ov_io_close_permanent(self->io, socket + 1000))
            teardown_result = -1;
        break;

    case TEARDOWN_CONNECT_AGAIN:
        // as ov_event_cc_connect does
        self->mode = TEARDOWN_USERDATA;
        ov_io_close_permanent(self->io, socket);
        teardown_result = ov_io_open_connection(self->io, self->config);
        return;

    case TEARDOWN_IO:
        ov_io_free(self->io);
        break;
    }

    // ASan reports whoever uses it from here on
    free(self);
}

static void teardown_is_connected(void *userdata, int socket) {

    struct teardown *self = userdata;
    (void)socket;
    teardown_connected += (NULL != self->io);
}

int test_teardown_in_close_callback(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    for (int mode = TEARDOWN_USERDATA; mode <= TEARDOWN_IO; mode++) {

        counter_userdata server = {0};
        ov_io *listener = ov_io_create((ov_io_config){.loop = loop});
        testrun(listener);
        ov_io_socket_config tcp = counter_config(&server, TCP);
        testrun(-1 != ov_io_open_listener(listener, tcp));

        // (the reconnects are looked at, not run)
        ov_io *io = ov_io_create((ov_io_config){
            .loop = loop, .limits.reconnect_interval_usec = 3600000000});
        testrun(io);

        struct teardown *user = calloc(1, sizeof(struct teardown));
        testrun(user);
        user->io = io;
        user->mode = mode;
        user->config = (ov_io_socket_config){
            .socket = tcp.socket,
            .auto_reconnect = true,
            .callbacks = {.userdata = user,
                          .io = counter_io,
                          .close = teardown_close,
                          .connected = teardown_is_connected}};

        teardown_closes = 0;
        teardown_connected = 0;
        teardown_result = 0;

        int client = ov_io_open_connection(io, user->config);
        testrun(-1 < client);
        run_loop(loop, 20 * 1000);
        testrun(1 == teardown_connected);

        testrun(ov_io_close(io, client));
        testrun(1 == teardown_closes);

        switch (mode) {

        case TEARDOWN_USERDATA:
            testrun(0 == teardown_result);
            break;

        case TEARDOWN_PERMANENT:
            testrun(1 == teardown_result);
            break;

        case TEARDOWN_CONNECT_AGAIN:
            // the new one only
            testrun(-1 < teardown_result);
            testrun(1 == ov_dict_count(io->connections));
            testrun(ov_list_is_empty(io->reconnects.list));
            testrun(NULL == io->in_close);

            // which has its userdata torn down as well
            testrun(ov_io_close(io, (int)teardown_result));
            testrun(2 == teardown_closes);
            break;

        case TEARDOWN_IO:
            io = NULL;
            break;
        }

        if (io) {
            testrun(NULL == io->in_close);
            testrun(ov_list_is_empty(io->reconnects.list));
            testrun(0 == ov_dict_count(io->connections));
            run_reconnect(io->timer.reconnects, io);
            run_loop(loop, 20 * 1000);
            testrun(NULL == ov_io_free(io));
        }

        testrun(NULL == ov_io_free(listener));
    }

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The first callback tears down what the second one is called with */
static void teardown_https_close(void *userdata, int socket) {

    struct teardown *self = userdata;
    (void)socket;
    teardown_closes++;
    ov_io_close_userdata(self->io, self);
    free(self);
}

int test_teardown_in_https_close_callback(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);

    struct teardown *user = calloc(1, sizeof(struct teardown));
    testrun(user);
    user->io = io;

    conn->config.callbacks = (ov_io_callback){
        .userdata = user, .close = teardown_https_close};
    conn->https.callbacks.userdata = user;
    conn->https.callbacks.close = teardown_https_close;

    teardown_closes = 0;
    testrun(ov_io_close(io, conn->socket));
    testrun(1 == teardown_closes);

    close(peer);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A connection may have fd 0 (a service without stdin): it was taken for none,
 * and kept its userdata */
int test_close_userdata_of_fd_0(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    int saved = dup(0);
    close(0);

    int listener = ov_io_open_listener(io, counter_config(&data, TCP));
    ssize_t closed = ov_io_close_userdata(io, &data);
    int left = (int)ov_dict_count(io->connections);

    // (before the checks: the other tests need it)
    if (-1 != saved) {
        dup2(saved, 0);
        close(saved);
    }

    testrun(0 == listener);
    testrun(1 == closed);
    testrun(0 == left);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_enable_domain(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(0 == io->domain.size);

    testrun(!ov_io_enable_domain(NULL, TEST_DOMAIN_NAME, test_cert,
                                 test_cert_key, test_dir, NULL, NULL));
    testrun(!ov_io_enable_domain(io, NULL, test_cert, test_cert_key, test_dir,
                                 NULL, NULL));
    testrun(!ov_io_enable_domain(io, TEST_DOMAIN_NAME, "/filedoesnotexist",
                                 test_cert_key, test_dir, NULL, NULL));
    testrun(0 == io->domain.size);

    /* The domain was written behind the end of the array, and the domains
     * which existed lost their TLS context with the next one. */

    testrun(ov_io_enable_domain(io, TEST_DOMAIN_NAME, test_cert, test_cert_key,
                                test_dir, NULL, NULL));
    testrun(1 == io->domain.size);

    testrun(ov_io_enable_domain(io, TEST_DOMAIN_NAME_ONE, test_cert_one,
                                test_cert_one_key, test_dir, NULL, NULL));
    testrun(2 == io->domain.size);

    testrun(ov_io_enable_domain(io, TEST_DOMAIN_NAME_TWO, test_cert_two,
                                test_cert_two_key, test_dir, NULL, NULL));
    testrun(3 == io->domain.size);

    // enabled once
    testrun(!ov_io_enable_domain(io, TEST_DOMAIN_NAME_ONE, test_cert_one,
                                 test_cert_one_key, test_dir, NULL, NULL));
    testrun(3 == io->domain.size);

    const char *names[] = {TEST_DOMAIN_NAME, TEST_DOMAIN_NAME_ONE,
                           TEST_DOMAIN_NAME_TWO};
    const char *certs[] = {test_cert, test_cert_one, test_cert_two};

    ov_io_socket_config tls = counter_config(&data, TLS);
    testrun(-1 != ov_io_open_listener(io, tls));

    for (size_t i = 0; i < 3; i++) {

        ov_domain *domain = ov_io_get_domain(io, names[i]);
        testrun(domain);
        testrun(OV_DOMAIN_MAGIC_BYTE == domain->magic_byte);
        testrun(domain->context.tls);
        testrun(0 == strcmp(domain->config.path, test_dir));

        // the certificate of the domain is presented for its name

        SSL_CTX *ctx = NULL;
        int fd = -1;

        SSL *ssl =
            tls_client(loop, tls.socket, certs[i], NULL, NULL, names[i], &ctx,
                       &fd);
        testrun(ssl);
        testrun(X509_V_OK == SSL_get_verify_result(ssl));

        size_t bytes = data.bytes;
        testrun(4 == SSL_write(ssl, "test", 4));
        run_loop(loop, 50 * 1000);
        testrun(bytes + 4 == data.bytes);

        const char *name = ov_io_get_socket_domain(io, data.socket);
        testrun(name);
        testrun(0 == strcmp(name, names[i]));

        SSL_free(ssl);
        SSL_CTX_free(ctx);
        close(fd);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_https_timeout_and_get(void) {

    counter_userdata data = {0};

    char buf[2000] = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    /* 2 s: the handshakes below are done well within it, also on a
     * host busy with other tests */
    ov_io_config config = {.loop = loop, .limits.timeout_usec = 2000 * 1000};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    ov_io_https_config https = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"})};

    testrun(-1 != ov_io_open_https(io, https));

    ov_io_socket_config tls = counter_config(&data, TLS);
    testrun(-1 != ov_io_open_listener(io, tls));

    SSL_CTX *ctx1 = NULL, *ctx2 = NULL, *ctx3 = NULL;
    int fd1 = -1, fd2 = -1, fd3 = -1;

    // TLS handshake done, but no HTTP request
    SSL *silent = tls_client(loop, https.socket, test_cert, NULL, NULL,
                             TEST_DOMAIN_NAME, &ctx1, &fd1);
    testrun(silent);

    // TLS handshake done and a request sent
    SSL *active = tls_client(loop, https.socket, test_cert, NULL, NULL,
                             TEST_DOMAIN_NAME, &ctx2, &fd2);
    testrun(active);

    // a file of the document root of the domain (its config)
    const char *request = "GET /" TEST_DOMAIN_NAME " HTTP/1.1\r\n"
                          "Host: " TEST_DOMAIN_NAME "\r\n\r\n";

    testrun((int)strlen(request) ==
            SSL_write(active, request, (int)strlen(request)));

    // TLS handshake done at a listener without HTTP
    SSL *plain = tls_client(loop, tls.socket, test_cert, NULL, NULL,
                            TEST_DOMAIN_NAME, &ctx3, &fd3);
    testrun(plain);

    // nothing but the end for the silent one
    int bytes = 0;
    for (size_t i = 0; i < 200; i++) {
        run_loop(loop, 100 * 1000);
        bytes = SSL_read(silent, buf, sizeof(buf));
        if ((bytes > 0) ||
            (SSL_ERROR_WANT_READ != SSL_get_error(silent, bytes)))
            break;
    }
    testrun(bytes <= 0);
    testrun(SSL_ERROR_WANT_READ != SSL_get_error(silent, bytes));
    ERR_clear_error();

    // the response
    bytes = SSL_read(active, buf, sizeof(buf) - 1);
    testrun(bytes > 0);
    testrun(0 == strncmp(buf, "HTTP/1.1 200", 12));
    testrun(NULL != strstr(buf, TEST_DOMAIN_NAME));

    // the others are not closed
    bytes = SSL_read(active, buf, sizeof(buf));
    testrun(bytes < 0);
    testrun(SSL_ERROR_WANT_READ == SSL_get_error(active, bytes));

    bytes = SSL_read(plain, buf, sizeof(buf));
    testrun(bytes < 0);
    testrun(SSL_ERROR_WANT_READ == SSL_get_error(plain, bytes));

    // two listeners, active and plain
    testrun(4 == ov_dict_count(io->connections));

    SSL_free(silent);
    SSL_free(active);
    SSL_free(plain);
    SSL_CTX_free(ctx1);
    SSL_CTX_free(ctx2);
    SSL_CTX_free(ctx3);
    close(fd1);
    close(fd2);
    close(fd3);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_process_get_index_path(void) {

    /* "index.html" is added to a path which ends with a slash: the path
     * was not checked for the space which is left for it. */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    conn->type = OV_IO_WEB_CONNECTION;

    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN_NAME);
    testrun(domain);

    // document root of PATH_MAX - 5 bytes, "/" is added for the request
    memset(domain->config.path, 0, PATH_MAX);
    domain->config.path[0] = '/';

    for (size_t i = 1; i + 2 < PATH_MAX - 5; i += 2) {
        domain->config.path[i] = 'a';
        domain->config.path[i + 1] = '/';
    }

    const char *request = "GET / HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME
                          "\r\n\r\n";

    ov_buffer *buffer = ov_buffer_from_string(request);
    testrun(buffer);

    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    ov_http_message *msg =
        ov_http_message_pop(&buffer, &io->config.http_message, &state);

    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS == state);

    testrun(process_get(conn, msg));
        testrun(peer_got_not_found(peer));

    msg = ov_http_message_free(msg);
    buffer = ov_buffer_free(buffer);

    testrun(ov_io_close(io, conn->socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_process_get_range(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    char dir[] = "/tmp/ov_io_range_XXXXXX";
    testrun(mkdtemp(dir));

    char path[PATH_MAX] = {0};
    snprintf(path, PATH_MAX, "%s/f.txt", dir);
    testrun(OV_FILE_SUCCESS ==
            ov_file_write(path, (const uint8_t *)"0123456789", 10, "w"));

    struct {
        const char *method;
        const char *range;
        const char *status;
        const char *content_range;
        const char *body;
    } cases[] = {
        {"GET", "bytes=0-0", "HTTP/1.1 206", "bytes 0-0/10", "0"},
        {"GET", "bytes=2-4", "HTTP/1.1 206", "bytes 2-4/10", "234"},
        {"GET", "bytes=7-", "HTTP/1.1 206", "bytes 7-9/10", "789"},
        {"GET", "bytes=7-99", "HTTP/1.1 206", "bytes 7-9/10", "789"},
        {"GET", "bytes=-2", "HTTP/1.1 206", "bytes 8-9/10", "89"},
        {"GET", "bytes=10-", "HTTP/1.1 416", "bytes */10", ""},
        {"GET", "bytes=0-1,3-4", "HTTP/1.1 200", NULL, "0123456789"},
        {"HEAD", "bytes=2-4", "HTTP/1.1 200", NULL, ""},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;

        ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN_NAME);
        testrun(domain);
        memset(domain->config.path, 0, PATH_MAX);
        strncpy(domain->config.path, dir, PATH_MAX - 1);

        char request[500] = {0};
        snprintf(request, sizeof(request),
                 "%s /f.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME
                 "\r\nRange: %s\r\n\r\n",
                 cases[i].method, cases[i].range);

        ov_buffer *buffer = ov_buffer_from_string(request);
        ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
        ov_http_message *msg =
            ov_http_message_pop(&buffer, &io->config.http_message, &state);
        testrun(msg);

        if (0 == strcmp("GET", cases[i].method))
            testrun(process_get(conn, msg));
        else
            testrun(process_head(conn, msg));

        for (size_t k = 0; k < 10; k++)
            loop->run(loop, OV_RUN_ONCE);

        char in[2000] = {0};
        testrun(0 < recv(peer, in, sizeof(in) - 1, MSG_DONTWAIT));

        testrun(0 == strncmp(in, cases[i].status, strlen(cases[i].status)));

        if (cases[i].content_range)
            testrun(strstr(in, cases[i].content_range));
        else
            testrun(!strstr(in, "Content-Range"));

        char *body = strstr(in, "\r\n\r\n");
        testrun(body);
        testrun(0 == strcmp(body + 4, cases[i].body));

        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);
        testrun(ov_io_close(io, conn->socket));
        close(peer);
    }

    unlink(path);
    rmdir(dir);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_socket_config_tls_options(void) {

    ov_io_socket_config config = {0};
    config.socket = (ov_socket_configuration){
        .type = TLS, .host = "127.0.0.1", .port = 1234};
    config.ssl.pqc = OV_PQC_POLICY_CLASSICAL;
    config.ssl.allow_tls12 = true;
    config.ssl.verify_depth = 7;

    // written, and read again
    ov_value *val = ov_io_socket_config_to_value(config);
    testrun(val);
    ov_io_socket_config out = ov_io_socket_config_from_value(val);
    testrun(OV_PQC_POLICY_CLASSICAL == out.ssl.pqc);
    testrun(out.ssl.allow_tls12);
    testrun(7 == out.ssl.verify_depth);

    // an unknown policy is not the one of the default
    testrun(ov_value_object_set(val, "pqc", ov_value_string("strickt")));
    out = ov_io_socket_config_from_value(val);
    testrun(OV_PQC_POLICY_STRICT == out.ssl.pqc);

    ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_config_from_value(void) {

    ov_value *conf = ov_value_object();
    ov_value *limits = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_LIMITS, limits));

    testrun(ov_value_object_set(limits, OV_KEY_TIMEOUT_USEC,
                                ov_value_int(1000)));
    testrun(ov_value_object_set(limits, OV_KEY_RECONNECT_USEC,
                                ov_value_int(-5)));
    testrun(ov_value_object_set(limits, "max_send_queue_bytes",
                                ov_value_int(2000)));
    testrun(ov_value_object_set(limits, "max_recv_buffer_bytes",
                                ov_value_int(3000)));
    testrun(ov_value_object_set(limits, "max_websocket_message_bytes",
                                ov_value_double(1e300)));
    testrun(ov_value_object_set(limits, "max_connections", ov_value_int(512)));
    testrun(ov_value_object_set(limits, "idle_timeout_usec",
                                ov_value_int(45000000)));

    ov_io_config config = ov_io_config_from_value(conf);

    testrun(1000 == config.limits.timeout_usec);
    testrun(2000 == config.limits.max_send_queue_bytes);
    testrun(3000 == config.limits.max_recv_buffer_bytes);
    testrun(512 == config.limits.max_connections);
    testrun(45000000 == config.limits.idle_timeout_usec);

    // out of range is the default
    testrun(0 == config.limits.reconnect_interval_usec);
    testrun(0 == config.limits.max_websocket_message_bytes);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    config.loop = loop;

    ov_io *io = ov_io_create(config);
    testrun(io);

    testrun(1000 == io->config.limits.timeout_usec);
    testrun(3000000 == io->config.limits.reconnect_interval_usec);
    testrun(2000 == io->config.limits.max_send_queue_bytes);
    testrun(3000 == io->config.limits.max_recv_buffer_bytes);
    testrun(OV_IO_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES ==
            io->config.limits.max_websocket_message_bytes);

    // HTTP bodies are limited by ov_http, not by max_recv_buffer_bytes
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES ==
            io->config.http_message.body.max_bytes);

    testrun(NULL == ov_io_free(io));

    // a configured HTTP body limit
    ov_value *http_message = ov_value_object();
    ov_value *body = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_HTTP_MESSAGE, http_message));
    testrun(ov_value_object_set(http_message, OV_KEY_BODY, body));
    testrun(ov_value_object_set(body, OV_KEY_MAX, ov_value_int(4096)));

    config = ov_io_config_from_value(conf);
    testrun(4096 == config.http_message.body.max_bytes);

    config.loop = loop;
    io = ov_io_create(config);
    testrun(io);
    testrun(4096 == io->config.http_message.body.max_bytes);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    conf = ov_value_free(conf);

    // auto_reconnect of a config without certificate
    conf = ov_value_object();
    testrun(ov_value_object_set(conf, "auto_reconnect", ov_value_true()));

    ov_io_socket_config socket_config = ov_io_socket_config_from_value(conf);
    testrun(socket_config.auto_reconnect);

    conf = ov_value_free(conf);

    // https require_origin config parsing
    conf = ov_value_object();
    testrun(ov_value_object_set(conf, "require_origin", ov_value_true()));
    ov_io_https_config https_cfg = ov_io_https_config_from_value(conf);
    testrun(!https_cfg.allow_missing_origin);
    conf = ov_value_free(conf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_security_regressions(void) {

    // 1. parse_range on exact non-NUL-terminated heap slices
    struct {
        const char *input;
        size_t size;
        RangeState state;
        size_t from;
        size_t last;
    } cases[] = {
        {"bytes=0-10", 100, RANGE_VALID, 0, 10},
        {"bytes=0-0", 100, RANGE_VALID, 0, 0},
        {"bytes=5-", 100, RANGE_VALID, 5, 99},
        {"bytes=0-", 100, RANGE_VALID, 0, 99},
        {"bytes=99-99", 100, RANGE_VALID, 99, 99},
        {"bytes=90-200", 100, RANGE_VALID, 90, 99},
        {"bytes=90-99999999999999999999999999", 100, RANGE_VALID, 90, 99},
        {"bytes=-10", 100, RANGE_VALID, 90, 99},
        {"bytes=-200", 100, RANGE_VALID, 0, 99},
        {"bytes=100-", 100, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=-0", 100, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=0-", 0, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=-1", 0, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=99999999999999999999999999-", 100, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=", 100, RANGE_IGNORE, 0, 0},
        {"bytes=-", 100, RANGE_IGNORE, 0, 0},
        {"bytes=0", 100, RANGE_IGNORE, 0, 0},
        {"bytes=10-5", 100, RANGE_IGNORE, 0, 0},
        {"bytes=0-10abc", 100, RANGE_IGNORE, 0, 0},
        {"bytes=0-1,5-6", 100, RANGE_IGNORE, 0, 0},
        {"items=0-10", 100, RANGE_IGNORE, 0, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t len = strlen(cases[i].input);
        uint8_t *buf = malloc(len);
        testrun(buf);
        memcpy(buf, cases[i].input, len);

        ov_http_header hdr = {
            .value = {.start = buf, .length = len},
        };
        size_t from = 123, last = 456;
        RangeState state = parse_range(&hdr, cases[i].size, &from, &last);
        testrun(state == cases[i].state);
        if (RANGE_VALID == state) {
            testrun(from == cases[i].from);
            testrun(last == cases[i].last);
        }
        free(buf);
    }

    // 2. extract_file_extension must stop at '/' and ignore dotfiles in parent dirs
    testrun(NULL == extract_file_extension(NULL));
    testrun(NULL == extract_file_extension("/srv/openvocs.org/README"));
    testrun(NULL == extract_file_extension("/srv/openvocs.org/dir."));
    testrun(NULL == extract_file_extension("/html"));
    const char *ext = extract_file_extension("/srv/openvocs.org/index.HTML");
    testrun(ext && 0 == strcmp(ext, "HTML"));

    // 3. parse_sni_extension RFC 6066 validation
    const uint8_t valid_sni[] = {
        0x00, 0x0e, // list_len = 14
        0x00,       // host_name (0)
        0x00, 0x0b, // name_len = 11
        'e', 'x', 'a', 'm', 'p', 'l', 'e', '.', 'o', 'r', 'g'};
    const uint8_t *host = NULL;
    size_t host_len = 0;
    testrun(parse_sni_extension(valid_sni, sizeof(valid_sni), &host, &host_len));
    testrun(host_len == 11);
    testrun(0 == memcmp(host, "example.org", 11));

    // truncated / oversized list_len / wrong name_type / empty hostname
    testrun(!parse_sni_extension(valid_sni, 4, &host, &host_len));
    testrun(!parse_sni_extension(valid_sni, sizeof(valid_sni) - 1, &host, &host_len));

    const uint8_t bad_type[] = {0x00, 0x04, 0x01, 0x00, 0x01, 'a'};
    testrun(!parse_sni_extension(bad_type, sizeof(bad_type), &host, &host_len));

    const uint8_t empty_name[] = {0x00, 0x03, 0x00, 0x00, 0x00};
    testrun(!parse_sni_extension(empty_name, sizeof(empty_name), &host, &host_len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      STREAMING JSON BUFFER
 *
 *      ------------------------------------------------------------------------
 */

typedef struct json_record {

    IoJsonBuffer *buffer;
    size_t values;
    size_t failures;
    int64_t last_a;
    bool drop_in_success;
    const char *push_in_success;

} json_record;

/*----------------------------------------------------------------------------*/

static void json_record_success(void *userdata, int socket, ov_value *val) {

    json_record *r = userdata;
    r->values++;

    ov_value const *a = ov_value_object_get(val, "a");
    if (a)
        r->last_a = ov_value_get_int(a);

    val = ov_value_free(val);

    if (r->drop_in_success) {
        r->drop_in_success = false;
        io_json_buffer_drop(r->buffer, socket);
    }

    if (r->push_in_success) {
        const char *push = r->push_in_success;
        r->push_in_success = NULL;
        io_json_buffer_push(
            r->buffer, socket,
            (ov_memory_pointer){(uint8_t *)push, strlen(push)});
    }
}

/*----------------------------------------------------------------------------*/

static void json_record_failure(void *userdata, int socket) {

    (void)socket;
    json_record *r = userdata;
    r->failures++;
}

/*----------------------------------------------------------------------------*/

static bool json_push(json_record *r, int socket, const char *text) {

    return io_json_buffer_push(
        r->buffer, socket, (ov_memory_pointer){(uint8_t *)text, strlen(text)});
}

/*----------------------------------------------------------------------------*/

int test_io_json_buffer_push(void) {

    json_record r = {0};
    r.buffer = io_json_buffer_create(1000, &r, json_record_success,
                                     json_record_failure);
    testrun(r.buffer);

    /* two values and whitespace in one push */
    testrun(json_push(&r, 1, " {\"a\":1}\n[1,2] \r\n"));
    testrun(2 == r.values);
    testrun(1 == r.last_a);

    /* byte by byte, with braces, brackets and escapes in strings */
    const char *value = "{\"s\":\"}]{[\\\"\\\\\",\"a\":2}";
    for (size_t i = 0; value[i]; ++i) {
        char byte[2] = {value[i], 0};
        testrun(json_push(&r, 1, byte));
        testrun(r.values == ((value[i + 1]) ? 2u : 3u));
    }
    testrun(2 == r.last_a);

    /* the state of each socket is its own */
    testrun(json_push(&r, 1, "{\"a\":"));
    testrun(json_push(&r, 2, "{\"a\":4}"));
    testrun(4 == r.last_a);
    testrun(json_push(&r, 1, "3}"));
    testrun(3 == r.last_a);
    testrun(5 == r.values);
    testrun(0 == r.failures);

    /* a scalar at the top is no message */
    testrun(!json_push(&r, 3, "1"));
    testrun(1 == r.failures);
    testrun(!json_push(&r, 3, "\"text\""));
    testrun(2 == r.failures);

    /* invalid JSON in a framed value */
    testrun(!json_push(&r, 3, "{\"a\" 1}"));
    testrun(3 == r.failures);

    /* a control character in a string */
    testrun(!json_push(&r, 3, "{\"a\":\"\x01\"}"));
    testrun(4 == r.failures);

    /* after a failure, the next value of the socket is read */
    testrun(json_push(&r, 3, "{\"a\":5}"));
    testrun(5 == r.last_a);

    /* more than max_bytes buffered */
    char big[1200];
    memset(big, ' ', sizeof(big));
    big[0] = '[';
    big[sizeof(big) - 1] = 0;
    testrun(!json_push(&r, 4, big));
    testrun(5 == r.failures);

    r.buffer = io_json_buffer_free(r.buffer);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_json_buffer_drop_in_success(void) {

    json_record r = {0};
    r.buffer = io_json_buffer_create(1000, &r, json_record_success,
                                     json_record_failure);
    testrun(r.buffer);

    /* dropped in the callback: what follows in the same push is gone */
    r.drop_in_success = true;
    testrun(json_push(&r, 1, "{\"a\":1}{\"a\":2}"));
    testrun(1 == r.values);
    testrun(1 == r.last_a);
    testrun(0 == ov_dict_count(r.buffer->streams));

    /* dropped and a new value begun in the callback */
    r.drop_in_success = true;
    r.push_in_success = "{\"a\":9";
    testrun(json_push(&r, 1, "{\"a\":3}{\"a\":4}"));
    testrun(2 == r.values);
    testrun(3 == r.last_a);
    testrun(1 == ov_dict_count(r.buffer->streams));

    testrun(json_push(&r, 1, "}"));
    testrun(3 == r.values);
    testrun(9 == r.last_a);
    testrun(0 == r.failures);

    r.buffer = io_json_buffer_free(r.buffer);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_json_buffer_large_value_in_pieces(void) {

    /* 8 MiB in 1400 byte pieces, each byte scanned once */
    size_t size = 8 * 1024 * 1024;

    json_record r = {0};
    r.buffer =
        io_json_buffer_create(size, &r, json_record_success, json_record_failure);
    testrun(r.buffer);

    char *text = calloc(1, size + 1);
    testrun(text);

    const char *head = "{\"a\":7,\"s\":\"";
    size_t head_len = strlen(head);
    memcpy(text, head, head_len);
    memset(text + head_len, 'x', size - head_len - 2);
    memcpy(text + size - 2, "\"}", 2);

    clock_t start = clock();

    for (size_t pos = 0; pos < size; pos += 1400) {
        size_t len = (size - pos < 1400) ? size - pos : 1400;
        testrun(io_json_buffer_push(
            r.buffer, 1, (ov_memory_pointer){(uint8_t *)text + pos, len}));
    }

    double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
    fprintf(stdout, "8 MiB in 1400 byte pieces: %.2f s\n", seconds);

    testrun(1 == r.values);
    testrun(7 == r.last_a);
    testrun(0 == r.failures);
    testrun(seconds < 5.0);

    free(text);
    r.buffer = io_json_buffer_free(r.buffer);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_process_get_symlink_escape(void) {

    /* A symlink inside a domain's document root pointing outside the root
     * must be rejected by realpath() containment in resolve_docroot_path(). */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    char base[] = "/tmp/ov_io_symlink_XXXXXX";
    testrun(mkdtemp(base));

    char root[PATH_MAX] = {0};
    char outside[PATH_MAX] = {0};
    char escape_link[PATH_MAX] = {0};
    char ok_file[PATH_MAX] = {0};

    snprintf(root, sizeof(root), "%s/www", base);
    testrun(0 == mkdir(root, 0700));
    snprintf(outside, sizeof(outside), "%s/secret.txt", base);
    snprintf(escape_link, sizeof(escape_link), "%s/leak.txt", root);
    snprintf(ok_file, sizeof(ok_file), "%s/ok.txt", root);

    FILE *f = fopen(outside, "wb");
    testrun(f);
    fputs("TOP_SECRET", f);
    fclose(f);

    f = fopen(ok_file, "wb");
    testrun(f);
    fputs("PUBLIC_OK", f);
    fclose(f);

    testrun(0 == symlink(outside, escape_link));

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    conn->type = OV_IO_WEB_CONNECTION;

    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN_NAME);
    testrun(domain);
    memset(domain->config.path, 0, PATH_MAX);
    strncpy(domain->config.path, root, PATH_MAX - 1);

    /* Symlink escaping docroot MUST be rejected for GET and HEAD,
     * as a file which is not there: 404, the content is not served */
    const char *req_escape = "GET /leak.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME
                             "\r\n\r\n";
    ov_buffer *buf = ov_buffer_from_string(req_escape);
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
    ov_http_message *msg =
        ov_http_message_pop(&buf, &io->config.http_message, &state);
    testrun(msg && (OV_HTTP_PARSER_SUCCESS == state));
    testrun(process_get(conn, msg));
        testrun(peer_got_not_found(peer));
    testrun(process_head(conn, msg));
        testrun(peer_got_not_found(peer));
    msg = ov_http_message_free(msg);
    buf = ov_buffer_free(buf);

    /* Legitimate file inside docroot MUST succeed */
    const char *req_ok = "GET /ok.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME
                         "\r\n\r\n";
    buf = ov_buffer_from_string(req_ok);
    state = OV_HTTP_PARSER_ERROR;
    msg = ov_http_message_pop(&buf, &io->config.http_message, &state);
    testrun(msg && (OV_HTTP_PARSER_SUCCESS == state));
    testrun(process_get(conn, msg));
    msg = ov_http_message_free(msg);
    buf = ov_buffer_free(buf);

    testrun(ov_io_close(io, conn->socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(escape_link);
    unlink(ok_file);
    unlink(outside);
    rmdir(root);
    rmdir(base);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void dummy_ws_cb(void *userdata, int socket, ov_value *msg) {
    UNUSED(userdata);
    UNUSED(socket);
    ov_value_free(msg);
}

static int test_security_hardening_http_ws(void) {

    // 1. peer_ip_bucket: IPv4, IPv6 /64 bucketing, IPv4-mapped IPv6, local
    {
        struct sockaddr_storage a = {0}, b = {0};
        char ba[64] = {0}, bb[64] = {0};

        // IPv4 distinct peers
        a.ss_family = AF_INET;
        b.ss_family = AF_INET;
        testrun(1 == inet_pton(AF_INET, "192.0.2.1",
                               &((struct sockaddr_in *)&a)->sin_addr));
        testrun(1 == inet_pton(AF_INET, "192.0.2.2",
                               &((struct sockaddr_in *)&b)->sin_addr));
        testrun(peer_ip_bucket(&a, ba, sizeof(ba)));
        testrun(peer_ip_bucket(&b, bb, sizeof(bb)));
        testrun(0 == strcmp(ba, "192.0.2.1"));
        testrun(0 == strcmp(bb, "192.0.2.2"));

        // IPv6 peers in the same /64 MUST share one bucket
        memset(&a, 0, sizeof(a));
        memset(&b, 0, sizeof(b));
        a.ss_family = AF_INET6;
        b.ss_family = AF_INET6;
        testrun(1 == inet_pton(AF_INET6, "2001:db8:abcd:1234::1",
                               &((struct sockaddr_in6 *)&a)->sin6_addr));
        testrun(1 == inet_pton(AF_INET6, "2001:db8:abcd:1234:dead:beef:1:2",
                               &((struct sockaddr_in6 *)&b)->sin6_addr));
        testrun(peer_ip_bucket(&a, ba, sizeof(ba)));
        testrun(peer_ip_bucket(&b, bb, sizeof(bb)));
        testrun(0 == strcmp(ba, bb));
        testrun(0 == strcmp(ba, "2001:db8:abcd:1234::/64"));

        // IPv6 peers in different /64 prefixes MUST get distinct buckets
        testrun(1 == inet_pton(AF_INET6, "2001:db8:abcd:1235::1",
                               &((struct sockaddr_in6 *)&b)->sin6_addr));
        testrun(peer_ip_bucket(&b, bb, sizeof(bb)));
        testrun(0 != strcmp(ba, bb));

        // IPv4-mapped IPv6 addresses MUST stay distinct per IPv4 peer
        testrun(1 == inet_pton(AF_INET6, "::ffff:192.0.2.10",
                               &((struct sockaddr_in6 *)&a)->sin6_addr));
        testrun(1 == inet_pton(AF_INET6, "::ffff:192.0.2.11",
                               &((struct sockaddr_in6 *)&b)->sin6_addr));
        testrun(peer_ip_bucket(&a, ba, sizeof(ba)));
        testrun(peer_ip_bucket(&b, bb, sizeof(bb)));
        testrun(0 == strcmp(ba, "192.0.2.10"));
        testrun(0 == strcmp(bb, "192.0.2.11"));

        // Local socket bucket
        memset(&a, 0, sizeof(a));
        a.ss_family = AF_UNIX;
        testrun(peer_ip_bucket(&a, ba, sizeof(ba)));
        testrun(0 == strcmp(ba, "local"));
    }

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop,
                           .limits.timeout_usec = 100 * 1000,
                           .limits.idle_timeout_usec = 250 * 1000,
                           .limits.max_connections = 2,
                           .limits.max_recv_buffer_bytes = 4096};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    testrun(4096 == io->config.frame.buffer.max_payload_bytes);

    int dummy_ud = 1;
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &dummy_ud, dummy_ws_cb));

    // 2. Host mismatch rejected on HTTP GET
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;
        int sock = conn->socket;
        uint64_t id = conn->id;

        /* answered with 400, then closed once that is sent (it was
         * closed without an answer) */
        const char *req = "GET / HTTP/1.1\r\nHost: evil.test\r\n\r\n";
        testrun(process_https_io(io, sock, id, (const uint8_t *)req,
                                 strlen(req)));
        Connection *live =
            ov_dict_get(io->connections, (void *)(intptr_t)sock);
        testrun(!live || live->closing);

        char answer[512] = {0};
        testrun(0 < recv(peer, answer, sizeof(answer) - 1, MSG_DONTWAIT));
        testrun(0 == strncmp(answer, "HTTP/1.1 400 ", 13));

        if (live)
            ov_io_close(io, sock);
        close(peer);
    }

    // 3. Unsupported HTTP version (HTTP/2.0) rejected by server
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;
        int sock = conn->socket;
        uint64_t id = conn->id;

        const char *req =
            "GET / HTTP/2.0\r\nHost: " TEST_DOMAIN_NAME "\r\n\r\n";
        testrun(!process_https_io(io, sock, id, (const uint8_t *)req,
                                  strlen(req)));
        testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)sock));
        close(peer);
    }

    // 4. WebSocket upgrade URI gating: unregistered URI returns 404 & does NOT upgrade
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;
        int sock = conn->socket;
        uint64_t id = conn->id;

        const char *req =
            "GET /unregistered HTTP/1.1\r\n"
            "Host: " TEST_DOMAIN_NAME "\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        testrun(process_https_io(io, sock, id, (const uint8_t *)req,
                                 strlen(req)));
        testrun(OV_IO_WEB_CONNECTION == conn->type);
        char resp[512] = {0};
        testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
        testrun(0 == strncmp(resp, "HTTP/1.1 404", 12));
        testrun(ov_io_close(io, sock));
        close(peer);
    }

    // 5. WebSocket Origin validation (disallowed https://evil.com, http:// downgrade,
    //    null origin, require_origin=true with absent Origin -> 403; valid https://domain:port -> 101)
    {
        const char *bad_origins[] = {
            "Origin: https://evil.com\r\n",
            "Origin: http://" TEST_DOMAIN_NAME "\r\n",
            "Origin: null\r\n",
            "Origin: https://" TEST_DOMAIN_NAME "\r\nOrigin: https://evil.com\r\n",
        };
        for (size_t i = 0; i < sizeof(bad_origins) / sizeof(bad_origins[0]);
             i++) {
            int peer = -1;
            Connection *conn = websocket_connection(io, &peer);
            testrun(conn);
            conn->type = OV_IO_WEB_CONNECTION;
            int sock = conn->socket;
            uint64_t id = conn->id;

            char req[512] = {0};
            snprintf(req, sizeof(req),
                     "GET /events HTTP/1.1\r\n"
                     "Host: " TEST_DOMAIN_NAME ":8443\r\n"
                     "%s"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
                     bad_origins[i]);

            testrun(process_https_io(io, sock, id, (const uint8_t *)req,
                                     strlen(req)));
            testrun(OV_IO_WEB_CONNECTION == conn->type);
            char resp[512] = {0};
            testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
            testrun(0 == strncmp(resp, "HTTP/1.1 403", 12));
            // a refusal of the config, no error of the peer (see peer events)
            testrun(OV_IO_PEER_REASON_NONE == conn->peer_reason);
            testrun(ov_io_close(io, sock));
            close(peer);
        }

        // a Host which is not the one of the domain: of the config as well,
        // a request without a Host is invalid
        for (int i = 0; i < 2; i++) {
            int peer = -1;
            Connection *conn = websocket_connection(io, &peer);
            testrun(conn);
            conn->type = OV_IO_WEB_CONNECTION;
            int sock = conn->socket;

            const char *req = (0 == i) ? "GET / HTTP/1.1\r\nHost: other.example\r\n\r\n"
                                       : "GET / HTTP/1.1\r\n\r\n";
            process_https_io(io, sock, conn->id, (const uint8_t *)req,
                             strlen(req));
            char resp[512] = {0};
            testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
            testrun(0 == strncmp(resp, "HTTP/1.1 400", 12));
            testrun(((0 == i) ? OV_IO_PEER_REASON_NONE
                              : OV_IO_PEER_REASON_PROTOCOL) == conn->peer_reason);
            if (ov_dict_get(io->connections, (void *)(intptr_t)sock))
                testrun(ov_io_close(io, sock));
            close(peer);
        }

        // require_origin=true rejects absent Origin
        {
            int peer = -1;
            Connection *conn = websocket_connection(io, &peer);
            testrun(conn);
            conn->type = OV_IO_WEB_CONNECTION;
            conn->https.allow_missing_origin = false;
            int sock = conn->socket;
            uint64_t id = conn->id;

            const char *req =
                "GET /events HTTP/1.1\r\n"
                "Host: " TEST_DOMAIN_NAME "\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n";
            testrun(process_https_io(io, sock, id, (const uint8_t *)req,
                                     strlen(req)));
            testrun(OV_IO_WEB_CONNECTION == conn->type);
            char resp[512] = {0};
            testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
            testrun(0 == strncmp(resp, "HTTP/1.1 403", 12));
            testrun(ov_io_close(io, sock));
            close(peer);
        }

        // Valid Origin with port + registered URI upgrades to 101
        {
            int peer = -1;
            Connection *conn = websocket_connection(io, &peer);
            testrun(conn);
            conn->type = OV_IO_WEB_CONNECTION;
            conn->https.allow_missing_origin = false;
            int sock = conn->socket;
            uint64_t id = conn->id;

            const char *req =
                "GET /events HTTP/1.1\r\n"
                "Host: " TEST_DOMAIN_NAME ":8443\r\n"
                "Origin: https://" TEST_DOMAIN_NAME ":8443\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n";
            testrun(process_https_io(io, sock, id, (const uint8_t *)req,
                                     strlen(req)));
            testrun(OV_IO_WEBSOCKET_CONNECTION == conn->type);
            char resp[512] = {0};
            testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
            testrun(0 == strncmp(resp, "HTTP/1.1 101", 12));
            testrun(ov_io_close(io, sock));
            close(peer);
        }
    }

    // 6. Early oversized WS frame header (10 bytes claiming 100 MiB) ends the connection at once
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        int sock = conn->socket;
        uint64_t id = conn->id;

        uint8_t huge_hdr[10] = {0x81, 0x80 | 127, 0x00, 0x00, 0x00,
                                0x00, 0x06,       0x40, 0x00, 0x00};
        testrun(process_https_io(io, sock, id, huge_hdr, sizeof(huge_hdr)));
        testrun(conn->lingering);
        testrun(ov_io_close(io, sock));
        testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)sock));
        close(peer);
    }

    // 7. WebSocket PING flood (>16 pings in a single read) closes connection
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        int sock = conn->socket;
        uint64_t id = conn->id;

        uint8_t burst[20 * 16] = {0};
        size_t pos = 0;
        for (size_t i = 0; i < 20; i++)
            pos += websocket_frame(burst + pos, 0x89, "p");

        testrun(!process_https_io(io, sock, id, burst, pos));
        testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)sock));
        close(peer);
    }

    // 8. Established accepted connection idle timeout reaps silent connections
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->listener = 999; // accepted connection
        conn->established = true;
        conn->last_update_usec =
            ov_time_get_current_time_usecs() - (500 * 1000);
        int sock = conn->socket;

        struct container1 c = {
            .now = ov_time_get_current_time_usecs(),
            .list = ov_list_create((ov_list_config){0}),
        };
        testrun(c.list);
        check_connection_timeout((void *)(intptr_t)sock, conn, &c);
        testrun(1 == ov_list_count(c.list));
        c.list = ov_list_free(c.list);

        testrun(ov_io_close(io, sock));
        close(peer);
    }

    // 9. process_get and process_head refuse FIFOs in docroot without
    //    blocking: 404
    {
        char dir[] = "/tmp/ov_io_fifo_XXXXXX";
        testrun(mkdtemp(dir));
        char fifo_path[PATH_MAX] = {0};
        snprintf(fifo_path, sizeof(fifo_path), "%s/pipe", dir);
        testrun(0 == mkfifo(fifo_path, 0600));

        ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN_NAME);
        testrun(domain);
        char saved_path[PATH_MAX] = {0};
        memcpy(saved_path, domain->config.path, PATH_MAX);
        memset(domain->config.path, 0, PATH_MAX);
        strncpy(domain->config.path, dir, PATH_MAX - 1);

        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;

        const char *get_req =
            "GET /pipe HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME "\r\n\r\n";
        ov_buffer *buf = ov_buffer_from_string(get_req);
        ov_http_parser_state st = OV_HTTP_PARSER_ERROR;
        ov_http_message *msg =
            ov_http_message_pop(&buf, &io->config.http_message, &st);
        testrun(msg && (OV_HTTP_PARSER_SUCCESS == st));
        testrun(process_get(conn, msg));
        testrun(peer_got_not_found(peer));
        msg = ov_http_message_free(msg);
        buf = ov_buffer_free(buf);

        const char *head_req =
            "HEAD /pipe HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME "\r\n\r\n";
        buf = ov_buffer_from_string(head_req);
        st = OV_HTTP_PARSER_ERROR;
        msg = ov_http_message_pop(&buf, &io->config.http_message, &st);
        testrun(msg && (OV_HTTP_PARSER_SUCCESS == st));
        testrun(process_head(conn, msg));
        testrun(peer_got_not_found(peer));
        msg = ov_http_message_free(msg);
        buf = ov_buffer_free(buf);

        memcpy(domain->config.path, saved_path, PATH_MAX);
        testrun(ov_io_close(io, conn->socket));
        close(peer);
        unlink(fifo_path);
        rmdir(dir);
    }

    // 10. Malformed WS handshake (bad key / bad version 426) responds 400/426
    //     and marks connection closing (never falls back to HTTP GET)
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;
        int sock = conn->socket;
        uint64_t id = conn->id;

        const char *bad_key =
            "GET /events HTTP/1.1\r\n"
            "Host: " TEST_DOMAIN_NAME "\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: short\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        testrun(process_https_io(io, sock, id, (const uint8_t *)bad_key,
                                 strlen(bad_key)));
        testrun(conn->closing);
        testrun(OV_IO_WEB_CONNECTION == conn->type);
        char resp[512] = {0};
        testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
        testrun(0 == strncmp(resp, "HTTP/1.1 400", 12));
        testrun(ov_io_close(io, sock));
        close(peer);
    }

    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->type = OV_IO_WEB_CONNECTION;
        int sock = conn->socket;
        uint64_t id = conn->id;

        const char *bad_ver =
            "GET /events HTTP/1.1\r\n"
            "Host: " TEST_DOMAIN_NAME "\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 8\r\n\r\n";
        testrun(process_https_io(io, sock, id, (const uint8_t *)bad_ver,
                                 strlen(bad_ver)));
        testrun(conn->closing);
        char resp[512] = {0};
        testrun(0 < recv(peer, resp, sizeof(resp) - 1, MSG_DONTWAIT));
        testrun(0 == strncmp(resp, "HTTP/1.1 426", 12));
        testrun(ov_io_close(io, sock));
        close(peer);
    }

    // 11. WebSocket 0-byte fragmented message completes cleanly, 0-byte
    //     continuation triggers incomplete_too_long, and >1024 fragments closes
    {
        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        conn->listener = 999;
        conn->established = true;
        int sock = conn->socket;
        uint64_t id = conn->id;

        uint8_t f[16] = {0};
        size_t len = websocket_frame(f, 0x01, "");
        testrun(process_https_io(io, sock, id, f, len));
        // 0-byte fragment MUST be treated as pending by check_connection_timeout
        uint64_t t0 = ov_time_get_current_time_usecs();
        struct container1 c = {
            .now = t0,
            .list = ov_list_create((ov_list_config){0}),
        };
        testrun(c.list);
        check_connection_timeout((void *)(intptr_t)sock, conn, &c);
        testrun(0 == ov_list_count(c.list));
        c.now = t0 + io->config.limits.incomplete_timeout_usec + 1000;
        conn->last_update_usec = c.now; // keep idle_timeout from firing
        check_connection_timeout((void *)(intptr_t)sock, conn, &c);
        testrun(1 == ov_list_count(c.list));
        c.list = ov_list_free(c.list);

        // Completing a 0-byte fragmented message MUST succeed (not disconnect)
        len = websocket_frame(f, 0x80, "");
        testrun(process_https_io(io, sock, id, f, len));
        testrun(NULL != ov_dict_get(io->connections, (void *)(intptr_t)sock));
        c = (struct container1){
            .now = ov_time_get_current_time_usecs(),
            .list = ov_list_create((ov_list_config){0}),
        };
        check_connection_timeout((void *)(intptr_t)sock, conn, &c);
        testrun(0 == ov_list_count(c.list));
        testrun(0 == conn->incomplete.since_usec);
        c.list = ov_list_free(c.list);

        // Exceeding fragment cap (1024) with 0-byte continuations closes socket
        len = websocket_frame(f, 0x01, "");
        testrun(process_https_io(io, sock, id, f, len));
        bool dropped = false;
        for (size_t i = 0; i < 1100; i++) {
            len = websocket_frame(f, 0x00, "");
            testrun(process_https_io(io, sock, id, f, len));
            if (conn->lingering) {
                dropped = true;
                break;
            }
        }
        testrun(dropped);
        testrun(ov_io_close(io, sock));
        testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)sock));
        close(peer);
    }

    // 12. Eviction prefers unestablished pre-TLS connections over established NAT
    {
        int p1 = -1, p2 = -1, p3 = -1, p4 = -1, p5 = -1;
        Connection *c1 = websocket_connection(io, &p1);
        Connection *c2 = websocket_connection(io, &p2);
        Connection *c3 = websocket_connection(io, &p3);
        Connection *c4 = websocket_connection(io, &p4);
        Connection *c5 = websocket_connection(io, &p5);
        testrun(c1 && c2 && c3 && c4 && c5);

        // 3 established connections in bucket "198.51.100.10"
        Connection *est[3] = {c1, c2, c3};
        for (size_t i = 0; i < 3; i++) {
            est[i]->listener = 999;
            est[i]->established = true;
            est[i]->last_update_usec = 100 + i;
            testrun(ip_bucket_inc(io, "198.51.100.10"));
            snprintf(est[i]->ip_bucket, sizeof(est[i]->ip_bucket),
                     "198.51.100.10");
            est[i]->counted_ip = true;
            io->accepted_connections++;
        }
        // 2 unestablished connections in bucket "203.0.113.20" (smaller bucket!)
        Connection *pre[2] = {c4, c5};
        for (size_t i = 0; i < 2; i++) {
            pre[i]->listener = 999;
            pre[i]->established = false;
            pre[i]->last_update_usec = 1000 + i;
            testrun(ip_bucket_inc(io, "203.0.113.20"));
            snprintf(pre[i]->ip_bucket, sizeof(pre[i]->ip_bucket),
                     "203.0.113.20");
            pre[i]->counted_ip = true;
            io->accepted_connections++;
        }

        int pre0_sock = c4->socket;
        uint64_t saved_max = io->config.limits.max_connections;
        io->config.limits.max_connections = io->accepted_connections;
        testrun(evict_for_peer(io, "192.0.2.99", NULL));
        io->config.limits.max_connections = saved_max;

        // Unestablished c4 must be evicted, NOT established c1/c2/c3!
        testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)pre0_sock));
        testrun(3 == ip_bucket_count(io, "198.51.100.10"));
        testrun(1 == ip_bucket_count(io, "203.0.113.20"));

        testrun(ov_io_close(io, c1->socket));
        testrun(ov_io_close(io, c2->socket));
        testrun(ov_io_close(io, c3->socket));
        testrun(ov_io_close(io, c5->socket));
        close(p1);
        close(p2);
        close(p3);
        close(p4);
        close(p5);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct wss_e2e_ctx {
    ov_io *io;
    size_t received;
    double ping_val;
    int last_socket;
} wss_e2e_ctx;

static void wss_e2e_cb(void *userdata, int socket, ov_value *input) {

    wss_e2e_ctx *ctx = userdata;
    ctx->received++;
    ctx->last_socket = socket;
    ctx->ping_val = ov_value_get_number(ov_value_object_get(input, "ping"));
    ov_value_free(input);

    const char *reply = "{\"pong\":true}";
    ov_io_send(ctx->io, socket,
               (ov_memory_pointer){.start = (uint8_t *)reply,
                                   .length = strlen(reply)});
}

static int ssl_read_http(ov_event_loop *loop, SSL *ssl, char *buf, size_t cap,
                         size_t expect_body_len) {

    size_t total = 0;
    for (size_t i = 0; i < 100 && total < cap; i++) {
        loop->run(loop, 10 * 1000);
        int n = SSL_read(ssl, buf + total, (int)(cap - total));
        if (n > 0) {
            total += (size_t)n;
            buf[total] = '\0';
            char *body = strstr(buf, "\r\n\r\n");
            if (body && (total - (size_t)((body + 4) - buf) >= expect_body_len))
                break;
        } else {
            int err = SSL_get_error(ssl, n);
            if (SSL_ERROR_WANT_READ != err && SSL_ERROR_WANT_WRITE != err)
                break;
        }
    }
    return (int)total;
}

static int ssl_read_until(ov_event_loop *loop, SSL *ssl, char *buf, size_t cap,
                          size_t min_bytes) {

    size_t total = 0;
    for (size_t i = 0; i < 100 && total < cap; i++) {
        loop->run(loop, 10 * 1000);
        int n = SSL_read(ssl, buf + total, (int)(cap - total));
        if (n > 0) {
            total += (size_t)n;
            if (total >= min_bytes)
                break;
        } else {
            int err = SSL_get_error(ssl, n);
            if (SSL_ERROR_WANT_READ != err && SSL_ERROR_WANT_WRITE != err)
                break;
        }
    }
    return (int)total;
}

int test_https_wss_sni_e2e(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop, .limits.timeout_usec = 5 * 1000 * 1000};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    /* Put a known 10-byte file in openvocs.test docroot */
    char dir[] = "/tmp/ov_io_e2e_XXXXXX";
    testrun(mkdtemp(dir));
    char fpath[PATH_MAX] = {0};
    snprintf(fpath, sizeof(fpath), "%s/sample.txt", dir);
    FILE *fp = fopen(fpath, "wb");
    testrun(fp);
    testrun(10 == fwrite("0123456789", 1, 10, fp));
    fclose(fp);

    ov_domain *dom = ov_io_get_domain(io, TEST_DOMAIN_NAME);
    testrun(dom);
    memset(dom->config.path, 0, PATH_MAX);
    strncpy(dom->config.path, dir, PATH_MAX - 1);

    /* Register WSS endpoint on openvocs.test */
    wss_e2e_ctx ws_ctx = {.io = io};
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/e2e", &ws_ctx,
                                          wss_e2e_cb));

    ov_io_https_config https = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"}),
    };
    testrun(-1 != ov_io_open_https(io, https));

    /* 1. Live TLS GET (200), HEAD (200), Range 206, Range 416 */
    const struct {
        const char *req;
        const char *expect_status;
        const char *expect_substr;
        const char *expect_body;
    } http_cases[] = {
        {
            "GET /sample.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME "\r\n\r\n",
            "HTTP/1.1 200",
            "Content-Length:10",
            "0123456789",
        },
        {
            "HEAD /sample.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME "\r\n\r\n",
            "HTTP/1.1 200",
            "Content-Length:10",
            "",
        },
        {
            "GET /sample.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME
            "\r\nRange: bytes=0-4\r\n\r\n",
            "HTTP/1.1 206",
            "bytes 0-4/10",
            "01234",
        },
        {
            "GET /sample.txt HTTP/1.1\r\nHost: " TEST_DOMAIN_NAME
            "\r\nRange: bytes=99-100\r\n\r\n",
            "HTTP/1.1 416",
            "bytes */10",
            "",
        },
    };

    for (size_t i = 0; i < sizeof(http_cases) / sizeof(http_cases[0]); i++) {
        SSL_CTX *ctx = NULL;
        int fd = -1;
        SSL *ssl = tls_client(loop, https.socket, test_cert, NULL, NULL,
                              TEST_DOMAIN_NAME, &ctx, &fd);
        testrun(ssl);

        testrun((int)strlen(http_cases[i].req) ==
                SSL_write(ssl, http_cases[i].req, (int)strlen(http_cases[i].req)));

        char resp[2048] = {0};
        int n = ssl_read_http(loop, ssl, resp, sizeof(resp) - 1,
                              strlen(http_cases[i].expect_body));
        testrun(n > 0);
        testrun(0 == strncmp(resp, http_cases[i].expect_status,
                             strlen(http_cases[i].expect_status)));
        testrun(NULL != strstr(resp, http_cases[i].expect_substr));
        char *body = strstr(resp, "\r\n\r\n");
        testrun(body);
        testrun(0 == strcmp(body + 4, http_cases[i].expect_body));

        SSL_shutdown(ssl);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        close(fd);
    }

    /* 2. Live TLS WSS upgrade + masked JSON text frame + server echo */
    {
        SSL_CTX *ctx = NULL;
        int fd = -1;
        SSL *ssl = tls_client(loop, https.socket, test_cert, NULL, NULL,
                              TEST_DOMAIN_NAME, &ctx, &fd);
        testrun(ssl);

        const char *upgrade =
            "GET /e2e HTTP/1.1\r\n"
            "Host: " TEST_DOMAIN_NAME "\r\n"
            "Origin: https://" TEST_DOMAIN_NAME "\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";

        testrun((int)strlen(upgrade) ==
                SSL_write(ssl, upgrade, (int)strlen(upgrade)));

        char resp[1024] = {0};
        int n = ssl_read_until(loop, ssl, resp, sizeof(resp) - 1, 32);
        testrun(n > 0);
        testrun(0 == strncmp(resp, "HTTP/1.1 101", 12));
        testrun(NULL != strstr(resp, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));

        /* Build masked RFC 6455 text frame for {"ping":42} */
        const char *payload = "{\"ping\":42}";
        size_t plen = strlen(payload);
        uint8_t frame[64] = {0};
        uint8_t mask[4] = {0x37, 0xfa, 0x21, 0x3d};
        frame[0] = 0x81; /* FIN | TEXT */
        frame[1] = (uint8_t)(0x80 | plen);
        memcpy(frame + 2, mask, 4);
        for (size_t k = 0; k < plen; k++)
            frame[6 + k] = (uint8_t)(payload[k] ^ mask[k % 4]);

        testrun((int)(6 + plen) == SSL_write(ssl, frame, (int)(6 + plen)));

        char echo[256] = {0};
        int en = ssl_read_until(loop, ssl, echo, sizeof(echo) - 1, 4);
        testrun(1 == ws_ctx.received);
        testrun(42 == ws_ctx.ping_val);
        testrun(en >= 2);
        testrun((uint8_t)echo[0] == 0x81); /* FIN | TEXT */
        uint8_t rlen = (uint8_t)(echo[1] & 0x7f);
        testrun(en == (int)(2 + rlen));
        testrun(0 == memcmp(echo + 2, "{\"pong\":true}", rlen));

        SSL_shutdown(ssl);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        close(fd);
    }

    /* 3. Live Multi-Domain SNI selection (one.test vs two.test) */
    {
        SSL_CTX *ctx1 = NULL, *ctx2 = NULL;
        int fd1 = -1, fd2 = -1;

        /* Peer verification against domain-specific CA proves SNI cert switch */
        SSL *s1 = tls_client(loop, https.socket, test_cert_one, NULL, NULL,
                             TEST_DOMAIN_NAME_ONE, &ctx1, &fd1);
        testrun(s1);
        testrun(X509_V_OK == SSL_get_verify_result(s1));

        SSL *s2 = tls_client(loop, https.socket, test_cert_two, NULL, NULL,
                             TEST_DOMAIN_NAME_TWO, &ctx2, &fd2);
        testrun(s2);
        testrun(X509_V_OK == SSL_get_verify_result(s2));

        SSL_shutdown(s1);
        SSL_free(s1);
        SSL_CTX_free(ctx1);
        close(fd1);

        SSL_shutdown(s2);
        SSL_free(s2);
        SSL_CTX_free(ctx2);
        close(fd2);
    }

    unlink(fpath);
    rmdir(dir);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG, JSON BUFFER, OWNER AND USERDATA EDGE CASES
 *
 *      ------------------------------------------------------------------------
 */

static uint32_t (*timer_set_original)(ov_event_loop *self,
                                      uint64_t relative_usec, void *data,
                                      bool (*callback)(uint32_t id,
                                                       void *data)) = NULL;
static int timer_set_calls = 0;
static int timer_set_fail_at = 0;

static uint32_t timer_set_spy(ov_event_loop *self, uint64_t relative_usec,
                              void *data,
                              bool (*callback)(uint32_t id, void *data)) {

    timer_set_calls++;

    if (timer_set_calls == timer_set_fail_at)
        return OV_TIMER_INVALID;

    return timer_set_original(self, relative_usec, data, callback);
}

/*----------------------------------------------------------------------------*/

int test_init_config_and_create_failures(void) {

    testrun(!init_config(NULL));

    ov_io_config none = {0};
    testrun(!init_config(&none));
    testrun(!ov_io_create(none));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    // values which are set are kept, the others get their defaults
    ov_io_config config = {.loop = loop,
                           .limits.threadlock_timeout_usec = 123456,
                           .limits.max_recv_buffer_bytes = 5000,
                           .frame.buffer.max_payload_bytes = 777};
    strcpy(config.name, "named");

    testrun(init_config(&config));
    testrun(123456 == config.limits.threadlock_timeout_usec);
    testrun(777 == config.frame.buffer.max_payload_bytes);
    testrun(5000 == config.limits.max_recv_buffer_bytes);
    testrun(3000000 == config.limits.timeout_usec);
    testrun(0 == strcmp(config.name, "named"));

    ov_io_config defaults = {.loop = loop,
                             .limits.max_recv_buffer_bytes = 5000};
    testrun(init_config(&defaults));
    testrun(300000 == defaults.limits.threadlock_timeout_usec);
    testrun(5000 == defaults.frame.buffer.max_payload_bytes);
    testrun(0 == strcmp(defaults.name, "io"));

    ov_io *io = ov_io_create(config);
    testrun(io);
    testrun(123456 == io->config.limits.threadlock_timeout_usec);
    testrun(777 == io->config.frame.buffer.max_payload_bytes);
    testrun(NULL == ov_io_free(io));

    // a loop which has no timer left: no io, for each of the two timers
    timer_set_original = loop->timer.set;
    loop->timer.set = timer_set_spy;

    for (int fail_at = 1; fail_at <= 2; fail_at++) {

        timer_set_calls = 0;
        timer_set_fail_at = fail_at;

        testrun(NULL == ov_io_create((ov_io_config){.loop = loop}));
        testrun(2 == timer_set_calls);
    }

    // and with timers again
    timer_set_calls = 0;
    timer_set_fail_at = 0;

    io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);
    testrun(2 == timer_set_calls);
    testrun(OV_TIMER_INVALID != io->timer.reconnects);
    testrun(OV_TIMER_INVALID != io->timer.timeouts);
    testrun(NULL == ov_io_free(io));

    loop->timer.set = timer_set_original;

    // a path without domains is no io
    ov_io_config no_domains = {.loop = loop};
    strcpy(no_domains.domain.path, "/this/path/does/not/exist");
    testrun(NULL == ov_io_create(no_domains));

    // ov_io_free of something else returns it
    uint16_t *other = calloc(1, sizeof(ov_io));
    testrun(other);
    testrun((ov_io *)other == ov_io_free((ov_io *)other));
    testrun(NULL == ov_io_free(NULL));
    testrun(NULL == ov_io_cast(other));
    free(other);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A timer which could not be set once was lost for good: no reconnects, or no
 * timeouts any more */
int test_timers_fail(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    timer_set_original = loop->timer.set;
    loop->timer.set = timer_set_spy;

    // the reconnects: set again with the timeouts
    timer_set_calls = 0;
    timer_set_fail_at = 1;
    uint32_t timer = io->timer.reconnects;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(run_reconnect(timer, io));
    testrun(OV_TIMER_INVALID == io->timer.reconnects);
    testrun(0 != io->timer.lost_usec);

    timer = io->timer.timeouts;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(run_timeout_check(timer, io));
    testrun(OV_TIMER_INVALID != io->timer.reconnects);
    testrun(OV_TIMER_INVALID != io->timer.timeouts);
    testrun(0 == io->timer.lost_usec);

    // the timeouts: set again with whatever happens, though not each time
    timer_set_calls = 0;
    timer = io->timer.timeouts;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(run_timeout_check(timer, io));
    testrun(OV_TIMER_INVALID == io->timer.timeouts);

    io->timer.lost_usec = ov_time_get_current_time_usecs();
    testrun(-1 != ov_io_open_listener(io, counter_config(&data, TCP)));
    testrun(OV_TIMER_INVALID == io->timer.timeouts);

    io->timer.lost_usec = 1;
    testrun(-1 != ov_io_open_listener(io, counter_config(&data, TCP)));
    testrun(OV_TIMER_INVALID != io->timer.timeouts);
    testrun(0 == io->timer.lost_usec);

    loop->timer.set = timer_set_original;
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_json_buffer_arguments(void) {

    json_record r = {0};

    testrun(!io_json_buffer_create(1000, &r, NULL, json_record_failure));
    testrun(!io_json_buffer_create(1000, &r, json_record_success, NULL));

    // max_bytes 0 is the default limit
    r.buffer =
        io_json_buffer_create(0, &r, json_record_success, json_record_failure);
    testrun(r.buffer);
    testrun(OV_IO_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES == r.buffer->max_bytes);
    testrun(&r == r.buffer->userdata);

    testrun(!io_json_buffer_push(NULL, 1,
                                 (ov_memory_pointer){(uint8_t *)"{}", 2}));
    testrun(!io_json_buffer_push(r.buffer, 1, (ov_memory_pointer){NULL, 2}));

    // nothing pushed: no stream is created for the socket
    testrun(io_json_buffer_push(r.buffer, 1,
                                (ov_memory_pointer){(uint8_t *)"{}", 0}));
    testrun(0 == ov_dict_count(r.buffer->streams));
    testrun(0 == r.values);
    testrun(0 == r.failures);

    testrun(!io_json_buffer_pending(NULL, 1));
    testrun(!io_json_buffer_pending(r.buffer, 1));
    testrun(!io_json_buffer_drop(NULL, 1));

    testrun(json_push(&r, 1, "{\"a\":"));
    testrun(1 == ov_dict_count(r.buffer->streams));
    testrun(io_json_buffer_pending(r.buffer, 1));
    testrun(!io_json_buffer_pending(r.buffer, 2));

    // the dropped start of a value is no part of the next one
    testrun(io_json_buffer_drop(r.buffer, 1));
    testrun(0 == ov_dict_count(r.buffer->streams));
    testrun(!io_json_buffer_pending(r.buffer, 1));
    testrun(io_json_buffer_drop(r.buffer, 1));

    testrun(json_push(&r, 1, "{\"a\":7}"));
    testrun(1 == r.values);
    testrun(7 == r.last_a);
    testrun(!io_json_buffer_pending(r.buffer, 1));

    // a buffer without streams
    ov_dict *streams = r.buffer->streams;
    r.buffer->streams = NULL;
    testrun(!json_push(&r, 1, "{\"a\":8}"));
    testrun(!io_json_buffer_pending(r.buffer, 1));
    testrun(!io_json_buffer_drop(r.buffer, 1));
    testrun(1 == r.values);
    testrun(0 == r.failures);
    r.buffer->streams = streams;

    r.buffer = io_json_buffer_free(r.buffer);
    testrun(NULL == io_json_buffer_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_json_success_and_failure(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));
    data.io = io;

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &data, counter_json));

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    // delivered to the callback of domain and uri
    json_success(io, socket, ov_value_object());
    testrun(1 == data.json);
    testrun(socket == data.socket);
    testrun(1 == conn->messages);

    // without io or value nothing is delivered
    json_success(NULL, socket, ov_value_object());
    json_success(io, socket, NULL);
    testrun(1 == data.json);
    testrun(1 == conn->messages);

    // no connection of that socket
    json_success(io, socket + 1000, ov_value_object());
    testrun(1 == data.json);
    testrun(1 == conn->messages);

    // a connection of a domain which does not exist: counted, not delivered
    strcpy(conn->domain, "unknown.test");
    json_success(io, socket, ov_value_object());
    testrun(1 == data.json);
    testrun(2 == conn->messages);
    testrun(conn == ov_dict_get(io->connections, (void *)(intptr_t)socket));

    // no failure without io
    json_failure(NULL, socket);
    testrun(conn == ov_dict_get(io->connections, (void *)(intptr_t)socket));

    // an uri without callback: closed
    strcpy(conn->domain, TEST_DOMAIN_NAME);
    strcpy(conn->uri, "/other");
    json_success(io, socket, ov_value_object());
    testrun(1 == data.json);
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    testrun(peer_closed_wait(peer));
    close(peer);

    // a failure closes the connection
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    json_failure(io, socket);
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)socket));
    testrun(peer_closed_wait(peer));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int owner_freed_calls = 0;
static void *owner_freed_userdata = NULL;

static void owner_freed(void *userdata) {

    owner_freed_calls++;
    owner_freed_userdata = userdata;
}

/*----------------------------------------------------------------------------*/

int test_ov_io_register_owner_and_close_userdata(void) {

    counter_userdata data = {0};
    counter_userdata other = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config config = {.loop = loop};
    strncpy(config.domain.path, test_resource_dir, PATH_MAX);

    ov_io *io = ov_io_create(config);
    testrun(ov_io_cast(io));

    uint16_t *no_io = calloc(1, sizeof(ov_io));
    testrun(no_io);

    testrun(!ov_io_register_owner(NULL, &data, owner_freed));
    testrun(!ov_io_register_owner((ov_io *)no_io, &data, owner_freed));
    testrun(!ov_io_register_owner(io, NULL, owner_freed));
    testrun(!ov_io_register_owner(io, &data, NULL));
    testrun(NULL == io->owners);

    testrun(-1 == ov_io_close_userdata(NULL, &data));
    testrun(-1 == ov_io_close_userdata((ov_io *)no_io, &data));
    testrun(-1 == ov_io_close_userdata(io, NULL));
    free(no_io);

    // no connection, no owner, no callback: nothing closed
    testrun(0 == ov_io_close_userdata(io, &data));

    testrun(ov_io_register_owner(io, &data, owner_freed));
    testrun(ov_io_register_owner(io, &other, owner_freed));
    testrun(2 == ov_list_count(io->owners));

    // callbacks of both userdata in one domain, an empty set in another
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/data",
                                          &data, counter_json));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/data2",
                                          &data, counter_json));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/other",
                                          &other, counter_json));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME_ONE, "/data",
                                          &data, counter_json));
    testrun(ov_io_disable_websocket_events(io, &data));

    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN_NAME);
    ov_domain *one = ov_io_get_domain(io, TEST_DOMAIN_NAME_ONE);
    testrun(domain);
    testrun(one);
    testrun(one->event_handler.uri);
    testrun(0 == ov_dict_count(one->event_handler.uri));
    testrun(1 == ov_dict_count(domain->event_handler.uri));

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/data",
                                          &data, counter_json));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/data2",
                                          &data, counter_json));
    testrun(3 == ov_dict_count(domain->event_handler.uri));

    /* A listener and a connection of data, a connection which has data as
     * userdata of its https callbacks only, and one of other. */

    ov_io_socket_config tcp = counter_config(&data, TCP);
    int listener = ov_io_open_listener(io, tcp);
    testrun(-1 != listener);

    int peer = -1;
    int peer_https = -1;
    int peer_other = -1;

    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    conn->config.callbacks.userdata = &data;
    conn->config.callbacks.close = counter_close;
    conn->config.auto_reconnect = true;
    int socket = conn->socket;

    Connection *https = websocket_connection(io, &peer_https);
    testrun(https);
    https->config.callbacks.userdata = &other;
    https->https.callbacks.userdata = &data;
    int socket_https = https->socket;

    Connection *kept = websocket_connection(io, &peer_other);
    testrun(kept);
    kept->config.callbacks.userdata = &other;
    kept->https.callbacks.userdata = &other;
    int socket_other = kept->socket;

    testrun(4 == ov_dict_count(io->connections));

    // the callbacks of the close, called as ov_dict_for_each does
    struct sockets_of_userdata found = {.userdata = &other, .mark = 1000};

    // (NULL is fd 0)
    testrun(mark_sockets_of_userdata(NULL, kept, &found));
    testrun(1 == found.count);
    testrun(1000 == kept->close_mark);
    kept->close_mark = 0;
    found.count = 0;
    testrun(mark_sockets_of_userdata((void *)(intptr_t)socket_other, NULL,
                                     &found));
    testrun(mark_sockets_of_userdata((void *)(intptr_t)socket_other, kept,
                                     NULL));
    testrun(mark_sockets_of_userdata((void *)(intptr_t)socket, conn, &found));
    testrun(0 == found.count);
    testrun(0 == conn->close_mark);
    testrun(conn->config.auto_reconnect);

    // (nothing has the mark)
    testrun(close_marked_socket((void *)(intptr_t)socket, NULL, &found));
    testrun(close_marked_socket((void *)(intptr_t)socket, conn, &found));
    testrun(4 == ov_dict_count(io->connections));

    testrun(3 == ov_io_close_userdata(io, &data));

    testrun(1 == ov_dict_count(io->connections));
    testrun(kept == ov_dict_get(io->connections,
                                (void *)(intptr_t)socket_other));
    testrun(!ov_dict_get(io->connections, (void *)(intptr_t)socket));
    testrun(!ov_dict_get(io->connections, (void *)(intptr_t)socket_https));
    testrun(!ov_dict_get(io->connections, (void *)(intptr_t)listener));
    testrun(peer_closed_wait(peer));
    testrun(peer_closed_wait(peer_https));
    testrun(!peer_closed(peer_other));

    // the callbacks and the owner of data are gone, those of other are not
    testrun(1 == ov_dict_count(domain->event_handler.uri));
    testrun(ov_dict_get(domain->event_handler.uri, "/other"));
    testrun(!ov_dict_get(domain->event_handler.uri, "/data"));
    testrun(!ov_dict_get(domain->event_handler.uri, "/data2"));
    testrun(1 == ov_list_count(io->owners));

    // again: nothing left of data
    testrun(0 == ov_io_close_userdata(io, &data));
    testrun(1 == ov_dict_count(io->connections));
    testrun(1 == ov_list_count(io->owners));

    /* An entry without connection is none of the userdata, callbacks and
     * owner of which are removed. */

    testrun(ov_io_register_owner(io, &data, owner_freed));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/data",
                                          &data, counter_json));
    testrun(2 == ov_list_count(io->owners));

    void *bad_key = (void *)(intptr_t)100000;
    testrun(ov_dict_set(io->connections, bad_key, NULL, NULL));
    testrun(0 == ov_io_close_userdata(io, &data));
    testrun(1 == ov_list_count(io->owners));
    testrun(!ov_dict_get(domain->event_handler.uri, "/data"));
    testrun(ov_dict_get(domain->event_handler.uri, "/other"));
    testrun(ov_dict_del(io->connections, bad_key));
    testrun(1 == ov_dict_count(io->connections));

    // a waiting reconnect of the userdata is dropped, others are kept
    ov_io_socket_config reconnect = counter_config(&data, TCP);
    reconnect.auto_reconnect = true;
    testrun(queue_reconnect(io, &reconnect));
    reconnect.callbacks.userdata = &other;
    testrun(queue_reconnect(io, &reconnect));
    testrun(2 == ov_list_count(io->reconnects.list));

    testrun(0 == ov_io_close_userdata(io, &data));
    testrun(1 == ov_list_count(io->reconnects.list));
    Reconnect *left = ov_list_get(io->reconnects.list, 1);
    testrun(left);
    testrun(&other == left->config.callbacks.userdata);

    /* ov_io_free tells the owners which are left, an owner without
     * callback is skipped. */

    struct owner *silent = calloc(1, sizeof(struct owner));
    testrun(silent);
    silent->userdata = &data;
    testrun(ov_list_queue_push(io->owners, silent));

    owner_freed_calls = 0;
    owner_freed_userdata = NULL;

    testrun(NULL == ov_io_free(io));
    testrun(1 == owner_freed_calls);
    testrun(&other == owner_freed_userdata);

    testrun(peer_closed_wait(peer_other));

    close(peer);
    close(peer_https);
    close(peer_other);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_open_unsupported_socket_type(void) {

    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));

    ov_io_socket_config udp = counter_config(&data, UDP);

    testrun(-1 == ov_io_open_listener(io, udp));
    testrun(0 == ov_dict_count(io->connections));

    udp.auto_reconnect = true;
    testrun(-1 == ov_io_open_connection(io, udp));
    testrun(0 == ov_dict_count(io->connections));
    testrun(ov_list_is_empty(io->reconnects.list));

    ov_io_socket_config dtls = counter_config(&data, TCP);
    dtls.socket.type = DTLS;
    testrun(-1 == ov_io_open_listener(io, dtls));
    testrun(-1 == ov_io_open_connection(io, dtls));
    testrun(0 == ov_dict_count(io->connections));
    testrun(ov_list_is_empty(io->reconnects.list));

    // no host, no callback
    ov_io_socket_config tcp = counter_config(&data, TCP);
    tcp.socket.host[0] = 0;
    testrun(-1 == ov_io_open_listener(io, tcp));
    tcp = counter_config(&data, TCP);
    tcp.callbacks.io = NULL;
    testrun(-1 == ov_io_open_listener(io, tcp));
    testrun(-1 == ov_io_open_connection(io, tcp));
    testrun(-1 == ov_io_open_listener(NULL, counter_config(&data, TCP)));
    testrun(-1 == ov_io_open_connection(NULL, counter_config(&data, TCP)));
    testrun(0 == ov_dict_count(io->connections));
    testrun(ov_list_is_empty(io->reconnects.list));

    testrun(0 == data.accepted);
    testrun(0 == data.connected);
    testrun(0 == data.closed);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_socket_configuration socket_from(ov_value *type, ov_value *host,
                                           ov_value *port) {

    ov_socket_configuration defaults = {.type = TLS, .port = 4711};
    strcpy(defaults.host, "default.host");

    ov_value *object = ov_value_object();

    if (type)
        ov_value_object_set(object, "type", type);
    if (host)
        ov_value_object_set(object, "host", host);
    if (port)
        ov_value_object_set(object, "port", port);

    ov_socket_configuration out = socket_config_from_value(object, defaults);
    ov_value_free(object);
    return out;
}

/*----------------------------------------------------------------------------*/

static bool socket_is_default(ov_socket_configuration config) {

    return (TLS == config.type) && (4711 == config.port) &&
           (0 == strcmp(config.host, "default.host"));
}

/*----------------------------------------------------------------------------*/

int test_socket_config_from_value(void) {

    ov_socket_configuration defaults = {.type = TLS, .port = 4711};
    strcpy(defaults.host, "default.host");

    // no object: the defaults
    testrun(socket_is_default(socket_config_from_value(NULL, defaults)));
    ov_value *string = ov_value_string("socket");
    testrun(socket_is_default(socket_config_from_value(string, defaults)));
    string = ov_value_free(string);

    // an empty object: the defaults
    testrun(socket_is_default(socket_from(NULL, NULL, NULL)));

    ov_socket_configuration c = socket_from(
        ov_value_string("tcp"), ov_value_string("127.0.0.1"),
        ov_value_int(8080));
    testrun(TCP == c.type);
    testrun(8080 == c.port);
    testrun(0 == strcmp(c.host, "127.0.0.1"));

    // each item on its own
    c = socket_from(ov_value_string("LOCAL"), NULL, NULL);
    testrun(LOCAL == c.type);
    testrun(4711 == c.port);
    testrun(0 == strcmp(c.host, "default.host"));

    c = socket_from(NULL, ov_value_string("host.test"), NULL);
    testrun(TLS == c.type);
    testrun(0 == strcmp(c.host, "host.test"));

    // type
    testrun(socket_is_default(
        socket_from(ov_value_string("carrier pigeon"), NULL, NULL)));
    testrun(socket_is_default(socket_from(ov_value_int(1), NULL, NULL)));

    // host
    testrun(socket_is_default(socket_from(NULL, ov_value_int(1), NULL)));

    char name[OV_HOST_NAME_MAX + 1] = {0};
    memset(name, 'a', OV_HOST_NAME_MAX);
    testrun(socket_is_default(socket_from(NULL, ov_value_string(name), NULL)));
    name[OV_HOST_NAME_MAX - 1] = 0;
    c = socket_from(NULL, ov_value_string(name), NULL);
    testrun(0 == strcmp(c.host, name));

    // port as int
    c = socket_from(NULL, NULL, ov_value_int(0));
    testrun(0 == c.port);
    c = socket_from(NULL, NULL, ov_value_int(65535));
    testrun(65535 == c.port);
    testrun(socket_is_default(socket_from(NULL, NULL, ov_value_int(-1))));
    testrun(socket_is_default(socket_from(NULL, NULL, ov_value_int(65536))));

    // port as double
    c = socket_from(NULL, NULL, ov_value_double(443.0));
    testrun(443 == c.port);
    c = socket_from(NULL, NULL, ov_value_double(65535.0));
    testrun(65535 == c.port);
    testrun(
        socket_is_default(socket_from(NULL, NULL, ov_value_double(-1.0))));
    testrun(
        socket_is_default(socket_from(NULL, NULL, ov_value_double(65536.0))));
    testrun(
        socket_is_default(socket_from(NULL, NULL, ov_value_double(80.5))));
    testrun(socket_is_default(
        socket_from(NULL, NULL, ov_value_double((double)INFINITY))));
    testrun(socket_is_default(
        socket_from(NULL, NULL, ov_value_double((double)NAN))));

    // port as something else
    testrun(
        socket_is_default(socket_from(NULL, NULL, ov_value_string("80"))));
    testrun(socket_is_default(socket_from(NULL, NULL, ov_value_true())));

    // an invalid port drops the host and type which were valid
    testrun(socket_is_default(
        socket_from(ov_value_string("tcp"), ov_value_string("127.0.0.1"),
                    ov_value_int(70000))));

    // and back
    ov_socket_configuration out = {.type = TCP, .port = 1234};
    strcpy(out.host, "host.test");

    ov_value *val = socket_config_to_value(out);
    testrun(val);
    testrun(0 == strcmp("host.test",
                        ov_value_get_string(ov_value_object_get(val, "host"))));
    testrun(1234 == ov_value_get_int(ov_value_object_get(val, "port")));
    testrun(0 == strcasecmp("tcp", ov_value_get_string(
                                       ov_value_object_get(val, "type"))));

    c = socket_config_from_value(val, defaults);
    testrun(TCP == c.type);
    testrun(1234 == c.port);
    testrun(0 == strcmp(c.host, "host.test"));
    val = ov_value_free(val);

    // no host is null
    out.host[0] = 0;
    val = socket_config_to_value(out);
    testrun(val);
    testrun(ov_value_is_null(ov_value_object_get(val, "host")));
    val = ov_value_free(val);

    // no type, no value
    out.type = NETWORK_TRANSPORT_TYPE_ERROR;
    testrun(NULL == socket_config_to_value(out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_value_get_limit(void) {

    ov_value *conf = ov_value_object();
    ov_value *limits = ov_value_object();
    testrun(ov_value_object_set(conf, "limits", limits));

    testrun(ov_value_object_set(limits, "int", ov_value_int(5)));
    testrun(ov_value_object_set(limits, "zero", ov_value_int(0)));
    testrun(ov_value_object_set(limits, "max",
                                ov_value_int(1000000000000000LL)));
    testrun(ov_value_object_set(limits, "huge",
                                ov_value_int(1000000000000001LL)));
    testrun(ov_value_object_set(limits, "double", ov_value_double(2500.7)));
    testrun(ov_value_object_set(limits, "small", ov_value_double(0.5)));
    testrun(ov_value_object_set(limits, "negative", ov_value_double(-3.0)));
    testrun(ov_value_object_set(limits, "nan", ov_value_double((double)NAN)));
    testrun(ov_value_object_set(limits, "big", ov_value_double(1.1e15)));
    testrun(ov_value_object_set(limits, "edge", ov_value_double(1e15)));
    testrun(ov_value_object_set(limits, "one", ov_value_double(1.0)));
    testrun(ov_value_object_set(limits, "string", ov_value_string("5")));

    testrun(5 == value_get_limit(conf, "/limits/int"));
    testrun(0 == value_get_limit(conf, "/limits/zero"));
    testrun(1000000000000000ULL == value_get_limit(conf, "/limits/max"));
    testrun(0 == value_get_limit(conf, "/limits/huge"));
    testrun(2500 == value_get_limit(conf, "/limits/double"));
    testrun(0 == value_get_limit(conf, "/limits/small"));
    testrun(0 == value_get_limit(conf, "/limits/negative"));
    testrun(0 == value_get_limit(conf, "/limits/nan"));
    testrun(0 == value_get_limit(conf, "/limits/big"));
    testrun(1000000000000000ULL == value_get_limit(conf, "/limits/edge"));
    testrun(1 == value_get_limit(conf, "/limits/one"));
    testrun(0 == value_get_limit(conf, "/limits/string"));
    testrun(0 == value_get_limit(conf, "/limits/missing"));
    testrun(0 == value_get_limit(NULL, "/limits/int"));

    conf = ov_value_free(conf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_config_from_value_nested(void) {

    /* { "io" : { "domain" : { "path" : ... }, "limits" : { ... } } } */

    ov_value *root = ov_value_object();
    ov_value *conf = ov_value_object();
    ov_value *domain = ov_value_object();
    ov_value *limits = ov_value_object();

    testrun(ov_value_object_set(root, OV_KEY_IO, conf));
    testrun(ov_value_object_set(conf, OV_KEY_DOMAIN, domain));
    testrun(ov_value_object_set(conf, OV_KEY_LIMITS, limits));
    testrun(ov_value_object_set(domain, OV_KEY_PATH,
                                ov_value_string("/some/domain/path")));
    testrun(ov_value_object_set(limits, "threadlock_timeout_usec",
                                ov_value_int(111)));
    testrun(ov_value_object_set(limits, "incomplete_timeout_usec",
                                ov_value_double(222.0)));
    testrun(ov_value_object_set(limits, "auth_timeout_usec",
                                ov_value_int(444)));
    // read from "io", not from the root
    testrun(ov_value_object_set(root, OV_KEY_LIMITS, ov_value_object()));

    ov_io_config config = ov_io_config_from_value(root);
    testrun(0 == strcmp(config.domain.path, "/some/domain/path"));
    testrun(111 == config.limits.threadlock_timeout_usec);
    testrun(222 == config.limits.incomplete_timeout_usec);
    testrun(444 == config.limits.auth_timeout_usec);
    testrun(0 == config.limits.timeout_usec);
    testrun(NULL == config.loop);

    // the object of "io" itself gives the same
    ov_io_config direct = ov_io_config_from_value(conf);
    testrun(0 == strcmp(direct.domain.path, "/some/domain/path"));
    testrun(111 == direct.limits.threadlock_timeout_usec);
    testrun(444 == direct.limits.auth_timeout_usec);

    // a path which is no string is no path
    testrun(ov_value_object_set(domain, OV_KEY_PATH, ov_value_int(1)));
    config = ov_io_config_from_value(root);
    testrun(0 == config.domain.path[0]);

    // nothing to read
    config = ov_io_config_from_value(NULL);
    testrun(0 == config.domain.path[0]);
    testrun(0 == config.limits.threadlock_timeout_usec);

    root = ov_value_free(root);

    /* { "webserver" : { "socket" : { ... }, "require_origin" : true } } */

    root = ov_value_object();
    ov_value *webserver = ov_value_object();
    ov_value *socket = ov_value_object();
    testrun(ov_value_object_set(root, "webserver", webserver));
    testrun(ov_value_object_set(webserver, "socket", socket));
    testrun(ov_value_object_set(socket, "host", ov_value_string("0.0.0.0")));
    testrun(ov_value_object_set(socket, "port", ov_value_int(8443)));
    testrun(ov_value_object_set(socket, "type", ov_value_string("TLS")));
    testrun(
        ov_value_object_set(webserver, "require_origin", ov_value_true()));

    ov_io_https_config https = ov_io_https_config_from_value(root);
    testrun(TLS == https.socket.type);
    testrun(8443 == https.socket.port);
    testrun(0 == strcmp(https.socket.host, "0.0.0.0"));
    testrun(!https.allow_missing_origin);

    https = ov_io_https_config_from_value(webserver);
    testrun(8443 == https.socket.port);
    testrun(!https.allow_missing_origin);

    // false only is false, missing is true
    testrun(
        ov_value_object_set(webserver, "require_origin", ov_value_false()));
    https = ov_io_https_config_from_value(root);
    testrun(https.allow_missing_origin);
    testrun(8443 == https.socket.port);

    testrun(ov_value_object_del(webserver, "require_origin"));
    https = ov_io_https_config_from_value(root);
    testrun(!https.allow_missing_origin);

    https = ov_io_https_config_from_value(NULL);
    testrun(!https.allow_missing_origin);
    testrun(0 == https.socket.port);
    testrun(0 == https.socket.host[0]);

    root = ov_value_free(root);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_socket_config_value(void) {

    /* A config without host comes back as it was: its host is written as
     * null, which was refused when read, type and port were lost */

    ov_io_socket_config no_host = {0};
    no_host.socket.type = TCP;
    no_host.socket.port = 4711;

    ov_value *no_host_val = ov_io_socket_config_to_value(no_host);
    testrun(no_host_val);
    testrun(ov_value_is_null(ov_value_pointer_get(no_host_val, "/socket/host")));

    ov_io_socket_config no_host_out =
        ov_io_socket_config_from_value(no_host_val);
    testrun(TCP == no_host_out.socket.type);
    testrun(4711 == no_host_out.socket.port);
    testrun(0 == no_host_out.socket.host[0]);
    no_host_val = ov_value_free(no_host_val);

    ov_io_socket_config in = {.auto_reconnect = true};
    in.socket.type = TLS;
    in.socket.port = 12345;
    strcpy(in.socket.host, "localhost");
    strcpy(in.ssl.domain, "domain.test");
    strcpy(in.ssl.certificate.cert, "/path/cert.pem");
    strcpy(in.ssl.certificate.key, "/path/key.pem");
    strcpy(in.ssl.ca.file, "/path/ca.pem");
    strcpy(in.ssl.ca.path, "/path/ca");
    strcpy(in.ssl.ca.client_ca, "/path/client_ca.pem");

    ov_value *val = ov_io_socket_config_to_value(in);
    testrun(val);

    const ov_value *cert = ov_value_object_get(val, "certificate");
    const ov_value *ca = ov_value_object_get(cert, "ca");
    testrun(cert);
    testrun(ca);

    testrun(0 == strcmp("domain.test", ov_value_get_string(ov_value_object_get(
                                           val, "domain"))));
    testrun(0 == strcmp("/path/cert.pem",
                        ov_value_get_string(
                            ov_value_object_get(cert, "certificate"))));
    testrun(0 == strcmp("/path/key.pem",
                        ov_value_get_string(ov_value_object_get(cert, "key"))));
    testrun(0 == strcmp("/path/ca.pem",
                        ov_value_get_string(ov_value_object_get(ca, "file"))));
    testrun(0 == strcmp("/path/ca",
                        ov_value_get_string(ov_value_object_get(ca, "path"))));
    testrun(0 == strcmp("/path/client_ca.pem",
                        ov_value_get_string(
                            ov_value_object_get(ca, "client_ca"))));
    testrun(ov_value_is_true(ov_value_object_get(val, "auto_reconnect")));
    testrun(12345 == ov_value_get_int(ov_value_pointer_get(val,
                                                           "/socket/port")));

    // and back
    ov_io_socket_config out = ov_io_socket_config_from_value(val);
    testrun(TLS == out.socket.type);
    testrun(12345 == out.socket.port);
    testrun(0 == strcmp(out.socket.host, "localhost"));
    testrun(0 == strcmp(out.ssl.domain, "domain.test"));
    testrun(0 == strcmp(out.ssl.certificate.cert, "/path/cert.pem"));
    testrun(0 == strcmp(out.ssl.certificate.key, "/path/key.pem"));
    testrun(0 == strcmp(out.ssl.ca.file, "/path/ca.pem"));
    testrun(0 == strcmp(out.ssl.ca.path, "/path/ca"));
    testrun(0 == strcmp(out.ssl.ca.client_ca, "/path/client_ca.pem"));
    testrun(out.auto_reconnect);
    testrun(!out.ssl.allow_tls12);
    testrun(0 == out.ssl.verify_depth);
    testrun(OV_PQC_POLICY_HYBRID == out.ssl.pqc);

    // TLS settings which are not written by ov_io_socket_config_to_value
    testrun(ov_value_object_set(val, "pqc", ov_value_string("strict")));
    testrun(ov_value_object_set(val, "allow_tls12", ov_value_true()));
    testrun(ov_value_object_set(val, "verify_depth", ov_value_int(7)));
    testrun(ov_value_object_set(val, "auto_reconnect", ov_value_false()));

    out = ov_io_socket_config_from_value(val);
    testrun(OV_PQC_POLICY_STRICT == out.ssl.pqc);
    testrun(out.ssl.allow_tls12);
    testrun(7 == out.ssl.verify_depth);
    testrun(!out.auto_reconnect);

    testrun(ov_value_object_set(val, "pqc", ov_value_string("classical")));
    testrun(ov_value_object_set(val, "allow_tls12", ov_value_false()));
    testrun(ov_value_object_set(val, "verify_depth", ov_value_double(255.0)));
    out = ov_io_socket_config_from_value(val);
    testrun(OV_PQC_POLICY_CLASSICAL == out.ssl.pqc);
    testrun(!out.ssl.allow_tls12);
    testrun(255 == out.ssl.verify_depth);

    // a depth which is out of range or no number is not used
    testrun(ov_value_object_set(val, "pqc", ov_value_int(1)));
    testrun(ov_value_object_set(val, "verify_depth", ov_value_int(256)));
    out = ov_io_socket_config_from_value(val);
    testrun(0 == out.ssl.verify_depth);

    // no policy at all: as for an unknown one
    testrun(OV_PQC_POLICY_STRICT == out.ssl.pqc);
    testrun(ov_value_object_set(val, "pqc", ov_value_null()));
    out = ov_io_socket_config_from_value(val);
    testrun(OV_PQC_POLICY_HYBRID == out.ssl.pqc);

    testrun(ov_value_object_set(val, "verify_depth", ov_value_int(-1)));
    out = ov_io_socket_config_from_value(val);
    testrun(0 == out.ssl.verify_depth);

    testrun(ov_value_object_set(val, "verify_depth",
                                ov_value_double((double)INFINITY)));
    out = ov_io_socket_config_from_value(val);
    testrun(0 == out.ssl.verify_depth);

    testrun(ov_value_object_set(val, "verify_depth", ov_value_string("3")));
    out = ov_io_socket_config_from_value(val);
    testrun(0 == out.ssl.verify_depth);

    val = ov_value_free(val);

    // an empty config: null for whatever is not set
    val = ov_io_socket_config_to_value((ov_io_socket_config){
        .socket.type = TCP});
    testrun(val);
    cert = ov_value_object_get(val, "certificate");
    ca = ov_value_object_get(cert, "ca");
    testrun(ov_value_is_null(ov_value_object_get(val, "domain")));
    testrun(ov_value_is_null(ov_value_object_get(cert, "certificate")));
    testrun(ov_value_is_null(ov_value_object_get(cert, "key")));
    testrun(ov_value_is_null(ov_value_object_get(ca, "file")));
    testrun(ov_value_is_null(ov_value_object_get(ca, "path")));
    testrun(ov_value_is_null(ov_value_object_get(ca, "client_ca")));
    testrun(ov_value_is_false(ov_value_object_get(val, "auto_reconnect")));
    testrun(ov_value_is_null(ov_value_pointer_get(val, "/socket/host")));

    out = ov_io_socket_config_from_value(val);
    testrun(0 == out.socket.host[0]);
    testrun(0 == out.ssl.domain[0]);
    testrun(0 == out.ssl.certificate.cert[0]);
    testrun(0 == out.ssl.certificate.key[0]);
    testrun(0 == out.ssl.ca.file[0]);
    testrun(0 == out.ssl.ca.path[0]);
    testrun(0 == out.ssl.ca.client_ca[0]);
    testrun(!out.auto_reconnect);
    val = ov_value_free(val);

    // a socket without type is left out, the other items are written
    val = ov_io_socket_config_to_value((ov_io_socket_config){
        .socket.type = NETWORK_TRANSPORT_TYPE_ERROR, .auto_reconnect = true});
    testrun(val);
    testrun(NULL == ov_value_object_get(val, "socket"));
    testrun(ov_value_is_true(ov_value_object_get(val, "auto_reconnect")));
    val = ov_value_free(val);

    // nothing to read
    out = ov_io_socket_config_from_value(NULL);
    testrun(0 == out.socket.host[0]);
    testrun(!out.auto_reconnect);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_connection_state_getters(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;
    testrun(0 != id);

    testrun(0 == ov_io_get_connection_id(NULL, socket));
    testrun(0 == ov_io_get_connection_id(io, socket + 1000));
    testrun(id == ov_io_get_connection_id(io, socket));

    testrun(NULL == ov_io_get_socket_domain(NULL, socket));
    testrun(NULL == ov_io_get_socket_domain(io, socket + 1000));
    testrun(0 == strcmp(TEST_DOMAIN_NAME, ov_io_get_socket_domain(io, socket)));

    // not accepted by a listener
    conn->listener = -1;
    testrun(!ov_io_is_accepted(NULL, socket, id));
    testrun(!ov_io_is_accepted(io, socket, id));
    testrun(!ov_io_set_authenticated(io, socket, id, true));
    testrun(!conn->authenticated);

    conn->listener = 5;
    testrun(ov_io_is_accepted(io, socket, id));
    testrun(ov_io_is_accepted(io, socket, 0));
    testrun(!ov_io_is_accepted(io, socket, id + 1));
    testrun(!ov_io_is_accepted(io, socket + 1000, 0));

    testrun(!ov_io_set_authenticated(NULL, socket, id, true));
    testrun(!ov_io_set_authenticated(io, socket + 1000, 0, true));
    testrun(!ov_io_set_authenticated(io, socket, id + 1, true));
    testrun(!conn->authenticated);
    testrun(ov_io_set_authenticated(io, socket, id, true));
    testrun(conn->authenticated);
    testrun(ov_io_set_authenticated(io, socket, 0, false));
    testrun(!conn->authenticated);

    testrun(!ov_io_debug_websocket(NULL, true));
    testrun(!ov_io_debug_ssl(NULL, true));
    testrun(ov_io_debug_websocket(io, true));
    testrun(io->debug.websocket);
    testrun(!io->debug.ssl);
    testrun(ov_io_debug_ssl(io, true));
    testrun(io->debug.ssl);
    testrun(ov_io_debug_websocket(io, false));
    testrun(ov_io_debug_ssl(io, false));
    testrun(!io->debug.websocket);
    testrun(!io->debug.ssl);

    testrun(NULL == ov_io_get_domain(NULL, TEST_DOMAIN_NAME));
    testrun(NULL == ov_io_get_domain(io, NULL));
    testrun(NULL == ov_io_get_domain(io, TEST_DOMAIN_NAME));

    testrun(!ov_io_send(NULL, socket, (ov_memory_pointer){(uint8_t *)"x", 1}));
    testrun(!ov_io_send(io, socket + 1000,
                        (ov_memory_pointer){(uint8_t *)"x", 1}));

    testrun(!ov_io_close(NULL, socket));
    testrun(ov_io_close(io, socket));
    testrun(0 == ov_io_get_connection_id(io, socket));
    testrun(peer_closed_wait(peer));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct reentrant_free_ctx {
    ov_io *io;
    int close_calls;
    bool call_free_in_close;
    bool try_reopen_in_close;
    int reopen_result;
    ov_io_socket_config reopen_cfg;
} reentrant_free_ctx;

static void reentrant_free_close_cb(void *userdata, int socket) {

    UNUSED(socket);
    reentrant_free_ctx *ctx = (reentrant_free_ctx *)userdata;
    if (!ctx)
        return;

    ctx->close_calls++;

    if (ctx->try_reopen_in_close) {
        ctx->try_reopen_in_close = false;
        ctx->reopen_result = ov_io_open_listener(ctx->io, ctx->reopen_cfg);
    }

    if (ctx->call_free_in_close) {
        ctx->call_free_in_close = false;
        ov_io_free(ctx->io);
    }
}

/*----------------------------------------------------------------------------*/

static int test_track_b_public_api_and_config(void) {

    /* (1) ov_io_send_to, ov_io_close_if, ov_io_close_permanent,
     *     ov_io_send(listener) safety */

    counter_userdata data = {0};
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config cfg = {.loop = loop};
    strncpy(cfg.domain.path, test_resource_dir, PATH_MAX - 1);
    ov_io *io = ov_io_create(cfg);
    testrun(ov_io_cast(io));
    data.io = io;

    ov_io_socket_config tcp = counter_config(&data, TCP);
    int listener = ov_io_open_listener(io, tcp);
    testrun(-1 != listener);
    uint64_t listener_id = ov_io_get_connection_id(io, listener);
    testrun(0 != listener_id);

    // ov_io_send / ov_io_send_to on a listener MUST fail and keep listener alive
    ov_memory_pointer ping = {.start = (uint8_t *)"ping", .length = 4};
    testrun(!ov_io_send(io, listener, ping));
    testrun(!ov_io_send_to(io, listener, listener_id, ping));
    Connection *lconn = ov_dict_get(io->connections, (void *)(intptr_t)listener);
    testrun(lconn && !lconn->closing && (OV_IO_LISTENER == lconn->type));

    // Accept a client on the listener (proves listener is still alive)
    int client_fd = ov_socket_create(tcp.socket, true, NULL);
    testrun(-1 != client_fd);
    run_loop(loop, 50 * 1000);
    testrun(1 == data.accepted);
    int server_conn_fd = data.socket;
    uint64_t server_conn_id = ov_io_get_connection_id(io, server_conn_fd);
    testrun(0 != server_conn_id);

    // ov_io_send_to rejects wrong ID, succeeds with valid ID
    testrun(!ov_io_send_to(NULL, server_conn_fd, server_conn_id, ping));
    testrun(!ov_io_send_to(io, server_conn_fd, server_conn_id + 1, ping));
    testrun(ov_io_send_to(io, server_conn_fd, server_conn_id, ping));

    uint8_t rbuf[16] = {0};
    struct pollfd pfd = {.fd = client_fd, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));
    testrun(4 == recv(client_fd, rbuf, sizeof(rbuf), 0));
    testrun(0 == memcmp(rbuf, "ping", 4));

    // ov_io_poll with OV_RUN_MAX must not overflow when data is immediately ready
    testrun(4 == send(client_fd, "pong", 4, 0));
    testrun(ov_io_poll(io, server_conn_fd, OV_RUN_MAX));

    // ov_io_close_if rejects wrong ID, closes with valid ID
    testrun(!ov_io_close_if(NULL, server_conn_fd, server_conn_id));
    testrun(!ov_io_close_if(io, server_conn_fd, server_conn_id + 1));
    testrun(server_conn_id == ov_io_get_connection_id(io, server_conn_fd));
    testrun(ov_io_close_if(io, server_conn_fd, server_conn_id));
    testrun(0 == ov_io_get_connection_id(io, server_conn_fd));
    testrun(peer_closed_wait(client_fd));
    close(client_fd);

    // ov_io_close_permanent clears auto_reconnect so no reconnect is queued
    int sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    ov_io_socket_config cli_cfg = counter_config(&data, TCP);
    cli_cfg.auto_reconnect = true;
    int reg = register_client_connection(io, sp[0], cli_cfg, true);
    testrun(sp[0] == reg);
    testrun(ov_io_close_permanent(io, reg));
    testrun(0 == ov_list_count(io->reconnects.list));
    close(sp[1]);

    // (2) ov_io_close_userdata also closes active WebSocket connections matched
    //     only via URI handler userdata
    counter_userdata ws_owner = {0};
    counter_userdata other_owner = {0};
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN_NAME, "/events",
                                          &ws_owner, counter_json));
    int ws_peer = -1;
    Connection *ws_conn = websocket_connection(io, &ws_peer);
    testrun(ws_conn);
    ws_conn->config.callbacks.userdata = &other_owner;
    ws_conn->https.callbacks.userdata = &other_owner;
    int ws_fd = ws_conn->socket;

    // json_success must drop message when conn->closing is true
    ws_conn->closing = true;
    uint64_t msgs_before = ws_conn->messages;
    json_success(io, ws_fd, ov_value_object());
    testrun(msgs_before == ws_conn->messages);
    ws_conn->closing = false;

    testrun(1 == ov_io_close_userdata(io, &ws_owner));
    testrun(NULL == ov_dict_get(io->connections, (void *)(intptr_t)ws_fd));
    testrun(peer_closed_wait(ws_peer));
    close(ws_peer);

    testrun(NULL == ov_io_free(io));

    /* (3) max_connections_per_ip when configured */
    ov_io_config per_ip_cfg = {.loop = loop,
                               .limits.max_connections = 10,
                               .limits.max_connections_per_ip = 2};
    strncpy(per_ip_cfg.domain.path, test_resource_dir, PATH_MAX - 1);
    io = ov_io_create(per_ip_cfg);
    testrun(ov_io_cast(io));

    data = (counter_userdata){.io = io};
    tcp = counter_config(&data, TCP);
    listener = ov_io_open_listener(io, tcp);
    testrun(-1 != listener);

    int c[3] = {-1, -1, -1};
    for (size_t i = 0; i < 3; i++) {
        c[i] = ov_socket_create(tcp.socket, true, NULL);
        testrun(-1 != c[i]);
        run_loop(loop, 20 * 1000);
    }
    testrun(2 == data.accepted);
    testrun(2 == io->accepted_connections);
    testrun(!peer_closed(c[0]));
    testrun(!peer_closed(c[1]));
    testrun(peer_closed_wait(c[2]));
    for (size_t i = 0; i < 3; i++)
        close(c[i]);
    testrun(NULL == ov_io_free(io));

    /* (4) Re-entrant ov_io_free from close callback during ov_io_close() */
    io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));
    reentrant_free_ctx rctx = {.io = io, .call_free_in_close = true};
    int rpeer = -1;
    Connection *rconn = websocket_connection(io, &rpeer);
    testrun(rconn);
    rconn->config.callbacks.userdata = &rctx;
    rconn->config.callbacks.close = reentrant_free_close_cb;
    int rfd = rconn->socket;

    // Must defer destruction safely until connection_free finishes, no UAF/double-free
    testrun(ov_io_close(io, rfd));
    testrun(1 == rctx.close_calls);
    testrun(peer_closed_wait(rpeer));
    close(rpeer);

    /* (5) Re-entrant ov_io_free AND re-open attempt from close callback during ov_io_free() */
    io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));
    rctx = (reentrant_free_ctx){
        .io = io,
        .call_free_in_close = true,
        .try_reopen_in_close = true,
        .reopen_result = 999,
        .reopen_cfg = counter_config(&data, TCP),
    };
    rpeer = -1;
    rconn = websocket_connection(io, &rpeer);
    testrun(rconn);
    rconn->config.callbacks.userdata = &rctx;
    rconn->config.callbacks.close = reentrant_free_close_cb;

    testrun(NULL == ov_io_free(io));
    testrun(1 == rctx.close_calls);
    testrun(-1 == rctx.reopen_result);
    testrun(peer_closed_wait(rpeer));
    close(rpeer);

    /* (6) Config parsing hardening: no_client_cert round-trip, oversized paths,
     *     fractional verify_depth, max_connections_per_ip & max_total_buffer_bytes */
    ov_io_socket_config sc_in = {0};
    sc_in.socket.type = TLS;
    strcpy(sc_in.socket.host, "127.0.0.1");
    sc_in.socket.port = 8443;
    sc_in.ssl.no_client_cert = true;

    ov_value *sc_val = ov_io_socket_config_to_value(sc_in);
    testrun(sc_val);
    testrun(ov_value_is_true(ov_value_object_get(sc_val, "no_client_cert")));
    ov_io_socket_config sc_out = ov_io_socket_config_from_value(sc_val);
    testrun(sc_out.ssl.no_client_cert);

    // Fractional verify_depth must be rejected
    testrun(ov_value_object_set(sc_val, "verify_depth", ov_value_double(3.5)));
    sc_out = ov_io_socket_config_from_value(sc_val);
    testrun(0 == sc_out.ssl.verify_depth);

    // Oversized path >= PATH_MAX must be rejected (empty config returned)
    char *huge = calloc(1, PATH_MAX + 16);
    testrun(huge);
    memset(huge, 'a', PATH_MAX + 5);
    testrun(ov_value_object_set(sc_val, "domain", ov_value_string(huge)));
    sc_out = ov_io_socket_config_from_value(sc_val);
    testrun(0 == sc_out.ssl.domain[0]);
    testrun(0 == sc_out.socket.port);
    sc_val = ov_value_free(sc_val);

    // Oversized domain.path in ov_io_config_from_value rejected
    ov_value *io_val = ov_value_object();
    ov_value *dom_obj = ov_value_object();
    testrun(ov_value_object_set(dom_obj, "path", ov_value_string(huge)));
    testrun(ov_value_object_set(io_val, "domain", dom_obj));
    ov_io_config parsed_io = ov_io_config_from_value(io_val);
    testrun(0 == parsed_io.domain.path[0]);
    io_val = ov_value_free(io_val);
    free(huge);

    // JSON parsing of max_connections_per_ip and max_total_buffer_bytes
    io_val = ov_value_object();
    ov_value *lim_obj = ov_value_object();
    testrun(ov_value_object_set(lim_obj, "max_connections_per_ip", ov_value_int(12)));
    testrun(ov_value_object_set(lim_obj, "max_total_buffer_bytes", ov_value_int(1048576)));
    testrun(ov_value_object_set(io_val, "limits", lim_obj));
    parsed_io = ov_io_config_from_value(io_val);
    testrun(12 == parsed_io.limits.max_connections_per_ip);
    testrun(1048576 == parsed_io.limits.max_total_buffer_bytes);
    io_val = ov_value_free(io_val);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_close_userdata_without_memory(void) {

    /* ov_io_close_userdata needed memory: without it nothing was closed, and
     * the connections and reconnects used the userdata, which was freed. */

    counter_userdata server = {0};
    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 3600000000});
    testrun(ov_io_cast(io));

    ov_io_socket_config tcp = counter_config(&server, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    ov_io_socket_config client = counter_config(&data, TCP);
    client.socket = tcp.socket;
    client.auto_reconnect = true;

    testrun(-1 != ov_io_open_connection(io, client));
    testrun(-1 != ov_io_open_connection(io, client));
    testrun(queue_reconnect(io, &client));

    const uint64_t deadline = ov_time_get_current_time_usecs() + 10000000;
    while (((2 > data.connected) || (2 > server.accepted)) &&
           (ov_time_get_current_time_usecs() < deadline))
        run_loop(loop, 10 * 1000);

    testrun(2 == data.connected);
    testrun(1 == ov_list_count(io->reconnects.list));

    calloc_failures = 1000;
    const ssize_t closed = ov_io_close_userdata(io, &data);
    const int calls = 1000 - calloc_failures;
    calloc_failures = 0;

    testrun(2 == closed);
    testrun(0 == calls);
    testrun(2 == data.closed);
    testrun(ov_list_is_empty(io->reconnects.list));

    // nobody calls back with it any more
    run_loop(loop, 50 * 1000);
    testrun(2 == data.closed);
    testrun(2 == data.connected);
    testrun(0 == ov_io_close_userdata(io, &data));

    testrun(NULL == ov_io_free(io));
    testrun(2 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_open_connection_calls_nobody(void) {

    /* The close callback of a connection which failed ran within
     * ov_io_open_connection: before the caller knew that it failed, and with
     * whatever the caller had locked. It is called by the loop. */

    counter_userdata server = {0};
    counter_userdata data = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 3600000000});
    testrun(ov_io_cast(io));

    ov_io_socket_config tcp = counter_config(&server, TCP);
    testrun(-1 != ov_io_open_listener(io, tcp));

    ov_io_socket_config client = counter_config(&data, TLS);
    client.socket = tcp.socket;
    client.socket.type = TLS;
    client.auto_reconnect = true;
    strcpy(client.ssl.ca.file, "/nonexistent/ca.pem");

    testrun(-1 == ov_io_open_connection(io, client));
    testrun(0 == data.closed);

    const uint64_t deadline = ov_time_get_current_time_usecs() + 10000000;
    while ((0 == data.closed) &&
           (ov_time_get_current_time_usecs() < deadline))
        run_loop(loop, 10 * 1000);

    testrun(1 == data.closed);
    testrun(0 == data.connected);

    // tried again later, once
    testrun(1 == ov_list_count(io->reconnects.list));

    testrun(0 == ov_io_close_userdata(io, &data));
    testrun(ov_list_is_empty(io->reconnects.list));

    // closed right after the failure: nobody uses the userdata later on
    data.closed = 0;
    client.auto_reconnect = false;
    testrun(-1 == ov_io_open_connection(io, client));
    testrun(0 == data.closed);
    ov_io_close_userdata(io, &data);
    const int closed = data.closed;
    run_loop(loop, 50 * 1000);
    testrun(closed == data.closed);
    testrun(ov_list_is_empty(io->reconnects.list));

    testrun(NULL == ov_io_free(io));
    testrun(closed == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_reconnect_interval(void) {

    /* The clients of a server which went down did not come back at the same
     * time, but with the same interval: they are spread. */

    ov_io io = {0};
    testrun(0 == reconnect_interval(&io));

    io.config.limits.reconnect_interval_usec = 3000000;

    uint64_t min = UINT64_MAX;
    uint64_t max = 0;

    for (int i = 0; i < 1000; i++) {

        const uint64_t usec = reconnect_interval(&io);
        testrun(3000000 <= usec);
        testrun(3000000 + 3000000 / 8 >= usec);
        if (usec < min) min = usec;
        if (usec > max) max = usec;
    }

    testrun(max - min > 100000);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_certificates_check(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(ov_io_cast(io));

    counter_userdata data = {0};
    ov_io_socket_config tls = counter_config(&data, TLS);
    strcpy(tls.ssl.certificate.cert, test_cert_one);
    strcpy(tls.ssl.certificate.key, test_cert_one_key);
    strcpy(tls.ssl.ca.file, test_cert_one);
    testrun(-1 != ov_io_open_listener(io, tls));

    const uint64_t day = 24ULL * 3600 * 1000 * 1000;

    // not at the start, each one was logged when it was loaded
    io->certificates.all_usec = 0;
    io_certificates_check(io);
    const uint64_t first = io->certificates.all_usec;
    testrun(0 != first);
    io_certificates_check(io);
    testrun(first == io->certificates.all_usec);

    // a day later
    io->certificates.all_usec = first - day;
    io_certificates_check(io);
    testrun(first <= io->certificates.all_usec);

    // a client: once a day, and for each other certificate
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    testrun(1 == SSL_CTX_use_certificate_chain_file(ctx, test_cert_one));

    io_client_certificate_log(io, ctx, "one");
    const uint64_t logged = io->certificates.client[0].usec;
    testrun(0 != logged);

    // neither with each connection, nor with clients of others in between
    io->certificates.client[0].usec = logged - 1000;
    for (size_t i = 0; i < 3; i++) {
        io_client_certificate_log(io, ctx, "one");
        testrun(logged - 1000 == io->certificates.client[0].usec);
        io_client_certificate_log(io, ctx, "two");
        testrun(logged <= io->certificates.client[1].usec);
        testrun(0 == io->certificates.client[2].usec);
        if (0 == i) io->certificates.client[1].usec = logged;
        testrun(logged == io->certificates.client[1].usec);
    }

    // a day later
    io->certificates.client[0].usec = logged - day;
    io_client_certificate_log(io, ctx, "one");
    testrun(logged <= io->certificates.client[0].usec);

    // without a certificate nothing is logged, and no place taken
    SSL_CTX *none = SSL_CTX_new(TLS_client_method());
    io_client_certificate_log(io, none, "none");
    testrun(0 == io->certificates.client[2].usec);
    SSL_CTX_free(none);

    // more than there is room for: the place of the one logged first
    for (size_t i = 2; i < OV_IO_CLIENT_CERTIFICATES; i++) {
        char name[20] = {0};
        snprintf(name, sizeof(name), "%zu", i);
        io_client_certificate_log(io, ctx, name);
        testrun(0 != io->certificates.client[i].usec);
    }
    const uint64_t second = io->certificates.client[1].path;
    const uint64_t third = io->certificates.client[2].path;
    io->certificates.client[1].usec = 1;
    io_client_certificate_log(io, ctx, "another");
    testrun(second != io->certificates.client[1].path);
    testrun(logged <= io->certificates.client[1].usec);
    testrun(third == io->certificates.client[2].path);

    io_certificates_check(NULL);
    io_client_certificate_log(NULL, ctx, "one");
    io_client_certificate_log(io, ctx, NULL);
    SSL_CTX_free(ctx);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

OV_TEST_RUN("ov_io", domains_init, test_security_regressions,
            test_security_hardening_http_ws, test_initial_input_timeout,
            test_https_wss_sni_e2e,

            test_ov_io_create, test_ov_io_free,

            test_ov_io_open_listener, test_ov_io_open_connection,

            test_connection_timeout, test_incomplete_message_timeout,
            test_websocket_input_many_frames,
            test_no_limit_per_ip, test_max_connections_global,
            test_max_connections_evict, test_max_connections_evict_net,
            test_auth_timeout,
            test_peer_events,
            test_tls_handshake_failure,
            test_websocket_input, test_ov_io_disable_websocket_events,
            test_ov_io_set_websocket_input,
            test_ov_io_send,
            test_ov_io_poll,
            test_tls_client_certificate,
            test_tls_client_verifies_peer_name, test_tls_read_pending, test_accept,
            test_ov_io_open_connection_thread,
            test_close_userdata_cancels_reconnect_in_flight,
            test_close_userdata_without_memory,
            test_open_connection_calls_nobody,
            test_reconnect_interval,
            test_certificates_check,
            test_teardown_in_close_callback,
            test_teardown_in_https_close_callback,
            test_close_userdata_of_fd_0, test_timers_fail,
            test_ov_io_enable_domain,
            test_https_timeout_and_get, test_process_get_index_path,
            test_process_get_range, test_process_get_symlink_escape,
            test_ov_io_config_from_value,
            test_ov_io_socket_config_tls_options,
            test_io_json_buffer_push, test_io_json_buffer_drop_in_success,
            test_io_json_buffer_large_value_in_pieces,
            test_init_config_and_create_failures,
            test_io_json_buffer_arguments, test_json_success_and_failure,
            test_ov_io_register_owner_and_close_userdata,
            test_open_unsupported_socket_type, test_socket_config_from_value,
            test_value_get_limit, test_ov_io_config_from_value_nested,
            test_ov_io_socket_config_value, test_connection_state_getters,
            test_track_b_public_api_and_config,

            domains_deinit);
