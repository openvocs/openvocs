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
        @file           ov_interconnect_test_helper.h
        @author         Töpfer, Markus

        @date           2026-01-15

        Shared test fixtures and helpers for the split ov_interconnect suites.

        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_test_helper_h
#define ov_interconnect_test_helper_h

#include "ov_interconnect_internal.h"
#include <ov_test/testrun.h>

#include <ov_test/ov_test.h>

#include <openssl/ssl.h>
#include <ov_base/ov_time.h>
#include <sys/stat.h>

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

#define TEST_DOMAIN_NAME "openvocs.test"
#define TEST_DOMAIN_NAME_ONE "one.test"
#define TEST_DOMAIN_NAME_TWO "two.test"

__attribute__((unused)) static const char *test_resource_dir = 0;
static const char *domain_config_file = 0;
static const char *domain_config_file_one = 0;
static const char *domain_config_file_two = 0;

/*----------------------------------------------------------------------------*/

static inline int domains_deinit(void) {

    /* The domain configs are within a directory of this process: the test
     * programs of ov_interconnect, run at once, used to share (rewrite and
     * delete) the ones within the resources of their build directory. */

    testrun(0 != test_resource_dir);

    if (domain_config_file)
        unlink(domain_config_file);
    if (domain_config_file_one)
        unlink(domain_config_file_one);
    if (domain_config_file_two)
        unlink(domain_config_file_two);

    free((char *)domain_config_file);
    free((char *)domain_config_file_one);
    free((char *)domain_config_file_two);
    domain_config_file = 0;
    domain_config_file_one = 0;
    domain_config_file_two = 0;

    rmdir(test_resource_dir);
    free((char *)test_resource_dir);
    test_resource_dir = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static inline char *domains_path(const char *dir, const char *name) {

    size_t size = strlen(dir) + strlen(name) + 2;
    char *path = calloc(1, size);
    if (path)
        snprintf(path, size, "%s/%s", dir, name);
    return path;
}

/*----------------------------------------------------------------------------*/

static inline int domains_init(void) {

    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0])
        tmp = "/tmp";

    char dir[PATH_MAX] = {0};
    int bytes = snprintf(dir, sizeof(dir), "%s/ov_interconnect_test_XXXXXX",
                         tmp);
    testrun((bytes > 0) && ((size_t)bytes < sizeof(dir)));
    testrun(NULL != mkdtemp(dir));

    test_resource_dir = strdup(dir);
    domain_config_file = domains_path(dir, TEST_DOMAIN_NAME);
    domain_config_file_one = domains_path(dir, TEST_DOMAIN_NAME_ONE);
    domain_config_file_two = domains_path(dir, TEST_DOMAIN_NAME_TWO);

    testrun(test_resource_dir && domain_config_file &&
            domain_config_file_one && domain_config_file_two);

    ov_value *conf = ov_value_object();
    ov_value *cert = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE, cert));

    ov_value *val = NULL;
    val = ov_value_string(TEST_DOMAIN_NAME);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_resource_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(OV_TEST_CERT);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(OV_TEST_CERT_KEY);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    testrun(ov_value_json_write_file(domain_config_file, conf, false));

    val = ov_value_string(TEST_DOMAIN_NAME_ONE);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_resource_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(OV_TEST_CERT_ONE);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(OV_TEST_CERT_ONE_KEY);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    testrun(ov_value_json_write_file(domain_config_file_one, conf, false));

    val = ov_value_string(TEST_DOMAIN_NAME_TWO);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_resource_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(OV_TEST_CERT_TWO);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(OV_TEST_CERT_TWO_KEY);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    testrun(ov_value_json_write_file(domain_config_file_two, conf, false));

    conf = ov_value_free(conf);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

/* How long to wait for something which has to happen: the machine may stand
 * still for some seconds. The wait is over once it happened. */
#define TEST_DEADLINE_USECS (10 * 1000 * 1000)

/* Runs of the eventloop a helper waits for something at most, the end if the
 * clock cannot be read. Far more than the deadline has. */
#define TEST_RUNS_MAX 100000

#define TEST_PASSWORD "password"
#define TEST_MIXER_PASSWORD "mixer password"

/*----------------------------------------------------------------------------*/

/* The file with the password the mixers log in with, removed at exit. */

__attribute__((unused)) static char test_mixer_password_file[64] = {0};
__attribute__((unused)) static pid_t test_mixer_password_owner = 0;

static inline void test_mixer_password_unlink(void) {

    if ((0 != test_mixer_password_file[0]) &&
        (getpid() == test_mixer_password_owner))
        unlink(test_mixer_password_file);
}

static const char *test_mixer_password_path(void) {

    if (0 != test_mixer_password_file[0])
        return test_mixer_password_file;

    snprintf(test_mixer_password_file, sizeof(test_mixer_password_file),
             "/tmp/ov_interconnect_test_password_%i", (int)getpid());

    FILE *fp = fopen(test_mixer_password_file, "w");
    if (!fp) {
        test_mixer_password_file[0] = 0;
        return "";
    }

    fputs(TEST_MIXER_PASSWORD "\n", fp);
    fclose(fp);

    test_mixer_password_owner = getpid();
    atexit(test_mixer_password_unlink);

    return test_mixer_password_file;
}

/*----------------------------------------------------------------------------*/

/* At least as many runs as the time has: what came while the machine stood
 * still is to be handled as well. */
static inline void run_loop(ov_event_loop *loop, uint64_t usecs) {

    uint64_t start = ov_time_get_current_time_usecs();

    for (uint64_t i = 0; (i <= usecs / (10 * 1000)) ||
                         (ov_time_get_current_time_usecs() - start < usecs);
         i++)
        loop->run(loop, 10 * 1000);

    return;
}

/*----------------------------------------------------------------------------*/

/* A free port of type at 127.0.0.1, other than taken: the port of a socket
 * is free again once it is closed, the next one may get the same (as the
 * signaling and the mixer socket, both TCP, did) */
static inline ov_socket_configuration test_dynamic_port(ov_socket_transport type,
                                                        uint16_t taken) {

    ov_socket_configuration socket = {0};

    for (size_t i = 0; i < 100; i++) {
        socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = type, .host = "127.0.0.1"});
        if (socket.port != taken)
            break;
    }

    return socket;
}

/*----------------------------------------------------------------------------*/

static inline ov_interconnect_config test_config(ov_event_loop *loop, ov_io *io) {

    ov_socket_configuration signaling = test_dynamic_port(TLS, 0);
    ov_socket_configuration media = test_dynamic_port(UDP, 0);

    ov_interconnect_config config = (ov_interconnect_config){
        .loop = loop,
        .io = io,
        .socket.client = false,
        .socket.signaling = signaling,
        .socket.media = media,
        .socket.internal = test_dynamic_port(UDP, media.port),
        .socket.mixer = test_dynamic_port(TCP, signaling.port),

        // no process is started by some test
        .mixer_process.disabled = true,

        .volume = 100,
        .encryption = true,
        .mixer_configure = true,
    };

    strcpy(config.name, "interconnect");
    strcpy(config.password, TEST_PASSWORD);
    strncpy(config.mixer_process.password, test_mixer_password_path(),
            PATH_MAX - 1);
    strncpy(config.tls.domains, test_resource_dir, PATH_MAX - 1);
    strcpy(config.tls.client.domain, TEST_DOMAIN_NAME);
    strncpy(config.tls.client.ca.file, OV_TEST_CERT, PATH_MAX - 1);

    strncpy(config.dtls.cert, OV_TEST_CERT, PATH_MAX - 1);
    strncpy(config.dtls.key, OV_TEST_CERT_KEY, PATH_MAX - 1);
    strncpy(config.dtls.ca.file, OV_TEST_CERT, PATH_MAX - 1);
    strncpy(config.dtls.srtp.profile, OV_DTLS_SRTP_PROFILES,
            OV_DTLS_PROFILE_MAX - 1);

    config.limits.keepalive_trigger_usec = 1000000;

    return config;
}

/*----------------------------------------------------------------------------*/

static inline bool setup_interconnect(ov_event_loop **loop_out, ov_io **io_out,
                               ov_interconnect **interconnect_out) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    if (!loop)
        return false;

    ov_io_config io_config = {.loop = loop};

    // the client role is back soon within the tests
    io_config.limits.reconnect_interval_usec = 100 * 1000;

    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    if (!io)
        return false;

    /* The ports are free when they are chosen, but another test which runs at
     * the same time may take one before it is opened: others then */

    ov_interconnect *inter = NULL;

    for (size_t i = 0; !inter && (i < 20); i++)
        inter = ov_interconnect_create(test_config(loop, io));

    if (!inter)
        return false;

    *loop_out = loop;
    *io_out = io;
    *interconnect_out = inter;

    return true;
}

/*----------------------------------------------------------------------------*/

static inline ov_value *generate_loop(ov_socket_configuration config) {

    ov_value *out = NULL;
    ov_socket_configuration_to_value(config, &out);
    return out;
}

/*----------------------------------------------------------------------------*/

static inline ov_value *generate_loop_config(void) {

    ov_value *out = ov_value_object();
    ov_value *interconnect = ov_value_object();
    ov_value *loops = ov_value_object();
    ov_value_object_set(out, "interconnect", interconnect);
    ov_value_object_set(interconnect, "loops", loops);

    ov_value *loop = generate_loop((ov_socket_configuration){
        .host = "224.0.0.1", .port = 60001, .type = UDP});
    ov_value_object_set(loops, "one", loop);

    loop = generate_loop((ov_socket_configuration){
        .host = "224.0.0.1", .port = 60002, .type = UDP});
    ov_value_object_set(loops, "two", loop);

    loop = generate_loop((ov_socket_configuration){
        .host = "224.0.0.1", .port = 60003, .type = UDP});
    ov_value_object_set(loops, "three", loop);

    return out;
}

/*----------------------------------------------------------------------------*/

/* Some remote of the signaling socket, which is no ov_interconnect. */
typedef struct Client {

    SSL *ssl;
    SSL_CTX *ctx;
    int fd;

} Client;

/*----------------------------------------------------------------------------*/

static inline void client_close(Client *client) {

    if (!client)
        return;

    if (client->ssl)
        SSL_free(client->ssl);

    if (client->ctx)
        SSL_CTX_free(client->ctx);

    if (-1 != client->fd)
        close(client->fd);

    *client = (Client){.fd = -1};
    return;
}

/*----------------------------------------------------------------------------*/

static inline bool client_open(ov_event_loop *loop, ov_interconnect *self,
                        Client *client) {

    *client = (Client){.fd = -1};

    client->fd = ov_socket_create(self->config.socket.signaling, true, NULL);
    if (-1 == client->fd)
        return false;

    // a blocking socket never came back from the TLS handshake below
    if (!ov_socket_ensure_nonblocking(client->fd)) {
        close(client->fd);
        client->fd = -1;
        return false;
    }

    client->ctx = SSL_CTX_new(TLS_client_method());
    if (!client->ctx)
        goto error;

    if (1 != SSL_CTX_load_verify_locations(client->ctx, OV_TEST_CERT, NULL))
        goto error;

    SSL_CTX_set_verify(client->ctx, SSL_VERIFY_PEER, NULL);

    client->ssl = SSL_new(client->ctx);
    if (!client->ssl)
        goto error;

    SSL_set_fd(client->ssl, client->fd);
    SSL_set_connect_state(client->ssl);
    SSL_set_tlsext_host_name(client->ssl, TEST_DOMAIN_NAME);

    uint64_t start = ov_time_get_current_time_usecs();

    /* The deadline, and a number of runs at most: a clock which cannot be
     * read (0) never said the time is over. */

    for (size_t i = 0; (i < TEST_RUNS_MAX) &&
                       (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS);
         i++) {

        loop->run(loop, 10 * 1000);

        int r = SSL_connect(client->ssl);
        if (1 == r)
            return true;

        int n = SSL_get_error(client->ssl, r);

        if ((SSL_ERROR_WANT_READ != n) && (SSL_ERROR_WANT_WRITE != n))
            break;
    }

error:
    client_close(client);
    return false;
}

/*----------------------------------------------------------------------------*/

static inline bool client_send(Client *client, const ov_value *msg) {

    char *str = ov_value_json_encode(msg);
    if (!str)
        return false;

    int len = (int)strlen(str);
    int r = SSL_write(client->ssl, str, len);

    str = ov_data_pointer_free(str);
    return (r == len);
}

/*----------------------------------------------------------------------------*/

/* The next message of the instance, NULL if there is none within usecs or
 * if the connection was closed (closed is set then). */
static inline ov_value *client_recv(ov_event_loop *loop, Client *client,
                                  uint64_t usecs, bool *closed) {

    char buf[8192] = {0};

    if (closed)
        *closed = false;

    uint64_t start = ov_time_get_current_time_usecs();

    for (size_t i = 0; (i < TEST_RUNS_MAX) &&
                       (ov_time_get_current_time_usecs() - start < usecs);
         i++) {

        loop->run(loop, 10 * 1000);

        int r = SSL_read(client->ssl, buf, sizeof(buf) - 1);

        if (r > 0)
            return ov_value_json_parse(buf, (size_t)r, ov_value_config_default(), NULL);

        int n = SSL_get_error(client->ssl, r);

        if ((SSL_ERROR_WANT_READ != n) && (SSL_ERROR_WANT_WRITE != n)) {

            if (closed)
                *closed = true;

            return NULL;
        }
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Sends the message (which is freed) and returns the response. */
static inline ov_value *client_request(ov_event_loop *loop, Client *client,
                                     ov_value *msg) {

    ov_value *out = NULL;

    if (msg && client_send(client, msg))
        out = client_recv(loop, client, TEST_DEADLINE_USECS, NULL);

    ov_value_free(msg);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Error code of the response to the message (which is freed), 0 for a
 * success response, UINT64_MAX for no response at all. */
static inline uint64_t client_request_code(ov_event_loop *loop, Client *client,
                                    ov_value *msg) {

    ov_value *res = client_request(loop, client, msg);

    if (!res || !ov_value_api_get_response(res)) {
        ov_value_free(res);
        return UINT64_MAX;
    }

    uint64_t code = ov_value_api_get_error_code(res);
    ov_value_free(res);
    return code;
}

/*----------------------------------------------------------------------------*/

/* A file with the password within the directory of the test, to be removed
 * with test_password_file_free. NULL if it cannot be written. */
static inline char *test_password_file(const char *name,
                                       const char *password) {

    char *path = domains_path(test_resource_dir, name);
    if (!path)
        return NULL;

    FILE *fp = fopen(path, "w");
    if (!fp) {
        free(path);
        return NULL;
    }

    fputs(password, fp);
    fputs("\n", fp);
    fclose(fp);
    chmod(path, S_IRUSR | S_IWUSR);

    return path;
}

/*----------------------------------------------------------------------------*/

static inline char *test_password_file_free(char *path) {

    if (path)
        unlink(path);

    free(path);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* "peers" of a config: one peer with the password file, the loops (JSON
 * array) and whatever else (JSON members with a leading comma, or "") */
static inline ov_value *test_peers(const char *name, const char *path,
                                   const char *loops, const char *more) {

    char buffer[2 * PATH_MAX] = {0};

    int bytes = snprintf(buffer, sizeof(buffer),
                         "{\"%s\":{\"password\":{\"path\":\"%s\"},"
                         "\"loops\":%s%s}}",
                         name, path, loops, more);

    if ((bytes < 0) || ((size_t)bytes >= sizeof(buffer)))
        return NULL;

    return ov_value_json_parse(buffer, (size_t)bytes,
                               ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

static inline ov_value *msg_register_as(const char *name,
                                        const char *password) {

    return ov_interconnect_msg_register(name, password);
}

/*----------------------------------------------------------------------------*/

static inline ov_value *msg_register(const char *password) {

    return ov_interconnect_msg_register("test", password);
}

/*----------------------------------------------------------------------------*/

static inline ov_value *msg_connect_media(ov_interconnect *self, uint16_t port) {

    return ov_interconnect_msg_connect_media(
        "test", OV_INTERCONNECT_DEFAULT_CODEC, "127.0.0.1", port,
        ov_dtls_get_fingerprint(self->dtls));
}

/*----------------------------------------------------------------------------*/

static inline ov_value *msg_connect_loops(void) {

    ov_value *out = ov_interconnect_msg_connect_loops();
    ov_value *par = ov_value_api_set_parameter(out);
    ov_value *loops = ov_value_array();
    ov_value_object_set(par, OV_KEY_LOOPS, loops);

    ov_value *item = ov_value_object();
    ov_value_object_set(item, OV_KEY_NAME, ov_value_string("one"));
    ov_value_object_set(item, OV_KEY_SSRC, ov_value_number(1234));
    ov_value_array_push(loops, item);

    return out;
}

/*----------------------------------------------------------------------------*/

/* Some "response" nobody asked for */
static inline ov_value *msg_response(const char *event, uint16_t port,
                                   const char *fingerprint) {

    ov_value *out = ov_value_api_message_create(event, NULL, 0);
    ov_value *res = ov_value_object();
    ov_value_object_set(out, OV_KEY_RESPONSE, res);

    ov_value_object_set(res, OV_KEY_HOST, ov_value_string("127.0.0.1"));
    ov_value_object_set(res, OV_KEY_PORT, ov_value_number(port));
    ov_value_object_set(res, OV_KEY_NAME, ov_value_string("test"));
    ov_value_object_set(res, OV_KEY_FINGERPRINT, ov_value_string(fingerprint));

    ov_value *loops = ov_value_array();
    ov_value_object_set(res, OV_KEY_LOOPS, loops);

    ov_value *item = ov_value_object();
    ov_value_object_set(item, OV_KEY_NAME, ov_value_string("one"));
    ov_value_object_set(item, OV_KEY_SSRC, ov_value_number(1234));
    ov_value_array_push(loops, item);

    return out;
}

/*----------------------------------------------------------------------------*/

/* A UDP socket at localhost, to see what is sent to its port */
static inline int udp_open(uint16_t *port) {

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});

    int socket = ov_socket_create(config, false, NULL);
    if (-1 == socket)
        return -1;

    ov_socket_ensure_nonblocking(socket);

    *port = config.port;
    return socket;
}

/*----------------------------------------------------------------------------*/

static inline bool udp_got_something(int socket) {

    char buf[2048] = {0};
    return (0 < recv(socket, buf, sizeof(buf), MSG_DONTWAIT));
}

/*----------------------------------------------------------------------------*/

/* Sends broker_login with the password, true if it is answered. The answer
 * is consumed, whatever it says. */
static inline bool mixer_login(ov_event_loop *loop, int mixer, const char *password) {

    char buffer[4096] = {0};

    ov_value *msg = ov_value_api_message_create("broker_login", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, "password", ov_value_string(password));
    char *str = ov_value_json_encode(msg);
    msg = ov_value_free(msg);

    ssize_t bytes = send(mixer, str, strlen(str), 0);
    str = ov_data_pointer_free(str);

    if (bytes <= 0)
        return false;

    uint64_t start = ov_time_get_current_time_usecs();
    size_t have = 0;

    while (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS) {

        loop->run(loop, 10 * 1000);

        bytes =
            recv(mixer, buffer + have, sizeof(buffer) - 1 - have, MSG_DONTWAIT);
        if (bytes > 0)
            have += (size_t)bytes;

        if (strstr(buffer, "broker_login"))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Connects as a mixer, logs in with the password (none for NULL) and
 * registers, -1 if the register is not answered with the configuration. */
static inline int add_mixer_login(ov_interconnect *self, ov_event_loop *loop,
                           bool do_register, const char *password) {

    char buffer[4096] = {0};

    int mixer = ov_socket_create(self->config.socket.mixer, true, NULL);
    if (-1 == mixer)
        return -1;

    ov_socket_ensure_nonblocking(mixer);
    run_loop(loop, 50 * 1000);

    if (!do_register)
        return mixer;

    if (password && !mixer_login(loop, mixer, password))
        goto error;

    ov_value *msg = ov_value_api_message_create("register", NULL, 0);
    char *str = ov_value_json_encode(msg);
    msg = ov_value_free(msg);

    ssize_t bytes = send(mixer, str, strlen(str), 0);
    str = ov_data_pointer_free(str);

    if (bytes <= 0)
        goto error;

    uint64_t start = ov_time_get_current_time_usecs();
    bytes = -1;

    while ((bytes < 0) &&
           (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS)) {

        loop->run(loop, 10 * 1000);
        bytes = recv(mixer, buffer, sizeof(buffer) - 1, 0);
    }

    if (bytes <= 0)
        goto error;

    // the configuration, MAY be followed by the acquire for some loop
    if (!strstr(buffer, "\"configure\""))
        goto error;

    return mixer;
error:
    close(mixer);
    return -1;
}

/*----------------------------------------------------------------------------*/

static inline int add_mixer(ov_interconnect *self, ov_event_loop *loop,
                     bool do_register) {

    return add_mixer_login(self, loop, do_register, TEST_MIXER_PASSWORD);
}

#endif /* ov_interconnect_test_helper_h */
