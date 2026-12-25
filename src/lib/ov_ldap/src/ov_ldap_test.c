/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ldap_test.c
        @author         Markus Töpfer

        @date           2022-03-06


        ------------------------------------------------------------------------
*/
#include "ov_ldap.c"
#include <ov_test/testrun.h>

#include <arpa/inet.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>

#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/*
 *      ------------------------------------------------------------------------
 *
 *      A fake LDAP server
 *
 *      Answers the first request of each connection with a BindResponse
 *      with some result code and keeps what it received.
 *
 *      ------------------------------------------------------------------------
 */

struct fake_server {

    pthread_t thread;
    pthread_mutex_t lock;

    int listener;
    int port;
    bool stop;

    // -1: no answer
    int result_code;

    int connections;
    uint8_t request[4096];
    size_t request_length;

    // if set: sent as it is instead of the BindResponse (result_code -1)
    uint8_t raw[64];
    size_t raw_length;

    // close the connection once the request was received
    bool hangup;
};

/*----------------------------------------------------------------------------*/

static void *fake_server_run(void *arg) {

    struct fake_server *server = arg;

    while (true) {

        pthread_mutex_lock(&server->lock);
        bool stop = server->stop;
        pthread_mutex_unlock(&server->lock);

        if (stop)
            break;

        struct pollfd fds = {.fd = server->listener, .events = POLLIN};
        if (1 != poll(&fds, 1, 20))
            continue;

        int conn = accept(server->listener, NULL, NULL);
        if (-1 == conn)
            continue;

        uint8_t buffer[4096] = {0};
        ssize_t bytes = -1;

        fds = (struct pollfd){.fd = conn, .events = POLLIN};
        if (1 == poll(&fds, 1, 2000))
            bytes = recv(conn, buffer, sizeof(buffer), 0);

        pthread_mutex_lock(&server->lock);
        int result_code = server->result_code;
        server->connections++;
        if (bytes > 0) {
            memcpy(server->request, buffer, bytes);
            server->request_length = bytes;
        }
        pthread_mutex_unlock(&server->lock);

        if ((bytes > 5) && (0x30 == buffer[0]) && (-1 != result_code)) {

            // SEQUENCE, length (maybe in long form), INTEGER message id
            size_t offset = 2;
            if (buffer[1] & 0x80)
                offset += buffer[1] & 0x7f;

            uint8_t id = 1;
            if (((ssize_t)offset + 2 < bytes) && (0x02 == buffer[offset]) &&
                (1 == buffer[offset + 1]))
                id = buffer[offset + 2];

            uint8_t response[] = {0x30, 0x0c, 0x02, 0x01, id,   0x61, 0x07,
                                  0x0a, 0x01, 0x00, 0x04, 0x00, 0x04, 0x00};

            response[9] = (uint8_t)result_code;
            send(conn, response, sizeof(response), MSG_NOSIGNAL);
        }

        pthread_mutex_lock(&server->lock);
        uint8_t raw[64] = {0};
        size_t raw_length = server->raw_length;
        memcpy(raw, server->raw, sizeof(raw));
        bool hangup = server->hangup;
        pthread_mutex_unlock(&server->lock);

        if ((bytes > 5) && (0 != raw_length))
            send(conn, raw, raw_length, MSG_NOSIGNAL);

        if (hangup) {
            close(conn);
            continue;
        }

        // until the client is done (unbind, close) or some time is over
        for (int i = 0; i < 150; i++) {

            pthread_mutex_lock(&server->lock);
            stop = server->stop;
            pthread_mutex_unlock(&server->lock);

            if (stop)
                break;

            fds = (struct pollfd){.fd = conn, .events = POLLIN};
            if (1 != poll(&fds, 1, 20))
                continue;

            if (0 >= recv(conn, buffer, sizeof(buffer), 0))
                break;
        }

        close(conn);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* server: static. A check which fails leaves the function of its test, while the
 * thread goes on: it wrote to the stack of the tests which followed. */
static bool fake_server_start(struct fake_server *server) {

    *server = (struct fake_server){.listener = -1};

    server->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (-1 == server->listener)
        return false;

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(sa);

    if ((0 != bind(server->listener, (struct sockaddr *)&sa, sizeof(sa))) ||
        (0 != listen(server->listener, 16)) ||
        (0 != getsockname(server->listener, (struct sockaddr *)&sa, &len)))
        return false;

    server->port = ntohs(sa.sin_port);

    pthread_mutex_init(&server->lock, NULL);
    return (0 == pthread_create(&server->thread, NULL, fake_server_run, server));
}

/*----------------------------------------------------------------------------*/

static void fake_server_stop(struct fake_server *server) {

    pthread_mutex_lock(&server->lock);
    server->stop = true;
    pthread_mutex_unlock(&server->lock);

    pthread_join(server->thread, NULL);
    pthread_mutex_destroy(&server->lock);
    close(server->listener);
}

/*----------------------------------------------------------------------------*/

static void fake_server_set(struct fake_server *server, int result_code) {

    pthread_mutex_lock(&server->lock);
    server->result_code = result_code;
    server->request_length = 0;
    memset(server->request, 0, sizeof(server->request));
    pthread_mutex_unlock(&server->lock);
}

/*----------------------------------------------------------------------------*/

static int fake_server_connections(struct fake_server *server) {

    pthread_mutex_lock(&server->lock);
    int connections = server->connections;
    pthread_mutex_unlock(&server->lock);
    return connections;
}

/*----------------------------------------------------------------------------*/

/* answer with these bytes (or with nothing and a closed connection) instead
 * of a BindResponse */
static void fake_server_set_raw(struct fake_server *server, const uint8_t *raw,
                                size_t length, bool hangup) {

    pthread_mutex_lock(&server->lock);
    server->result_code = -1;
    server->raw_length = 0;
    memset(server->raw, 0, sizeof(server->raw));
    if (raw && (length <= sizeof(server->raw))) {
        memcpy(server->raw, raw, length);
        server->raw_length = length;
    }
    server->hangup = hangup;
    pthread_mutex_unlock(&server->lock);
}

/*----------------------------------------------------------------------------*/

/* true if the last request of the server contains the string */
static bool fake_server_received(struct fake_server *server,
                                 const char *string) {

    bool found = false;
    size_t length = strlen(string);

    pthread_mutex_lock(&server->lock);

    for (size_t i = 0; i + length <= server->request_length; i++) {

        if (0 == memcmp(server->request + i, string, length)) {
            found = true;
            break;
        }
    }

    pthread_mutex_unlock(&server->lock);
    return found;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Helper
 *
 *      ------------------------------------------------------------------------
 */

struct result {

    int calls;
    ov_ldap_auth_result result;
    char uuid[64];
};

/*----------------------------------------------------------------------------*/

static void cb_result(void *userdata, const char *uuid,
                      ov_ldap_auth_result result) {

    struct result *res = userdata;
    res->calls++;
    res->result = result;
    snprintf(res->uuid, sizeof(res->uuid), "%s", uuid);
}

/*----------------------------------------------------------------------------*/

/* run the loop until the callback was called, at most usecs */
static bool wait_for_result(ov_event_loop *loop, struct result *res,
                            uint64_t usecs) {

    int calls = res->calls;
    uint64_t start = ov_time_get_current_time_usecs();

    while ((res->calls == calls) &&
           (ov_time_get_current_time_usecs() - start < usecs))
        loop->run(loop, 10 * 1000);

    return (res->calls != calls);
}

/*----------------------------------------------------------------------------*/

static ov_ldap_config test_config(ov_event_loop *loop,
                                  const struct fake_server *server) {

    ov_ldap_config config = {.loop = loop,
                             .tls.mode = OV_LDAP_TLS_NONE,
                             .timeout.network_timeout_usec = 500 * 1000};

    snprintf(config.host, sizeof(config.host), "127.0.0.1:%i", server->port);
    snprintf(config.user_dn_tree, sizeof(config.user_dn_tree),
             "ou=people,dc=openvocs,dc=org");

    return config;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ldap_user_dn(void) {

    char dn[100] = {0};
    const char *tree = "ou=people,dc=test";

    testrun(ov_ldap_user_dn(dn, sizeof(dn), "john", tree));
    testrun(0 == strcmp(dn, "uid=john,ou=people,dc=test"));

    testrun(!ov_ldap_user_dn(NULL, sizeof(dn), "john", tree));
    testrun(!ov_ldap_user_dn(dn, 0, "john", tree));
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), NULL, tree));
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), "john", NULL));
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), "", tree));
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), "john", ""));
    testrun(0 == dn[0]);

    /* A name was able to select some other entry: "x,ou=admins" was
     * uid=x,ou=admins,<tree> */

    testrun(ov_ldap_user_dn(dn, sizeof(dn), "x,ou=admins", tree));
    testrun(0 == strcmp(dn, "uid=x\\2Cou\\3Dadmins,ou=people,dc=test"));

    testrun(ov_ldap_user_dn(dn, sizeof(dn), "a+b\"c;d<e>f\\g", tree));
    testrun(0 == strcmp(dn, "uid=a\\2Bb\\22c\\3Bd\\3Ce\\3Ef\\5Cg,"
                            "ou=people,dc=test"));

    // space and # at the start, space at the end
    testrun(ov_ldap_user_dn(dn, sizeof(dn), " a b ", tree));
    testrun(0 == strcmp(dn, "uid=\\20a b\\20,ou=people,dc=test"));

    testrun(ov_ldap_user_dn(dn, sizeof(dn), "#a#", tree));
    testrun(0 == strcmp(dn, "uid=\\23a#,ou=people,dc=test"));

    testrun(ov_ldap_user_dn(dn, sizeof(dn), " ", tree));
    testrun(0 == strcmp(dn, "uid=\\20,ou=people,dc=test"));

    // UTF-8 as it is
    testrun(ov_ldap_user_dn(dn, sizeof(dn), "t\xc3\xb6pfer", tree));
    testrun(0 == strcmp(dn, "uid=t\xc3\xb6pfer,ou=people,dc=test"));

    // control characters are no part of a name
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), "a\nb", tree));
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), "a\x7f", tree));
    testrun(!ov_ldap_user_dn(dn, sizeof(dn), "\x01", tree));

    // exact fit, and one byte less: nothing is cut
    size_t need = strlen("uid=john,ou=people,dc=test") + 1;
    testrun(ov_ldap_user_dn(dn, need, "john", tree));
    testrun(!ov_ldap_user_dn(dn, need - 1, "john", tree));
    testrun(0 == dn[0]);

    need = strlen("uid=a\\2C,ou=people,dc=test") + 1;
    testrun(ov_ldap_user_dn(dn, need, "a,", tree));
    testrun(!ov_ldap_user_dn(dn, need - 1, "a,", tree));

    // the longest user with each character escaped fits the DN used
    char user[OV_LDAP_USER_MAX + 1] = {0};
    memset(user, ',', OV_LDAP_USER_MAX);

    char long_tree[OV_LDAP_USER_DN_TREE] = {0};
    memset(long_tree, 'x', OV_LDAP_USER_DN_TREE - 1);

    char long_dn[IMPL_DN_LENGTH] = {0};
    testrun(ov_ldap_user_dn(long_dn, sizeof(long_dn), user, long_tree));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ldap_config config_from_string(const char *string) {

    ov_value *val = ov_value_json_parse(string, strlen(string), ov_value_config_default(), NULL);
    ov_ldap_config config = ov_ldap_config_from_value(val);
    ov_value_free(val);
    return config;
}

/*----------------------------------------------------------------------------*/

int test_ov_ldap_config_from_value(void) {

    ov_ldap_config config = ov_ldap_config_from_value(NULL);
    testrun(0 == config.host[0]);

    config = config_from_string(
        "{\"ldap\":{\"host\":\"ldap.test\",\"user_dn_tree\":\"ou=p\","
        "\"role_dn_tree\":\"ou=r\",\"user\":\"u\",\"password\":\"p\","
        "\"domain\":\"d\",\"filter\":\"f\",\"update_time\":\"01:02:03\","
        "\"roles\":true,\"timeout\":{\"network\":1500000},"
        "\"tls\":{\"mode\":\"ldaps\",\"ca\":{\"file\":\"/ca.pem\","
        "\"path\":\"/ca\"}}}}");

    testrun(0 == strcmp(config.host, "ldap.test"));
    testrun(0 == strcmp(config.user_dn_tree, "ou=p"));
    testrun(0 == strcmp(config.role_dn_tree, "ou=r"));
    testrun(0 == strcmp(config.user, "u"));
    testrun(0 == strcmp(config.pass, "p"));
    testrun(0 == strcmp(config.domain, "d"));
    testrun(0 == strcmp(config.filter, "f"));
    testrun(0 == strcmp(config.time, "01:02:03"));
    testrun(config.roles);
    testrun(1500000 == config.timeout.network_timeout_usec);
    testrun(OV_LDAP_TLS_LDAPS == config.tls.mode);
    testrun(0 == strcmp(config.tls.ca.file, "/ca.pem"));
    testrun(0 == strcmp(config.tls.ca.path, "/ca"));

    // without the "ldap" object, TLS is StartTLS if nothing is said
    config = config_from_string("{\"host\":\"ldap.test\"}");
    testrun(0 == strcmp(config.host, "ldap.test"));
    testrun(OV_LDAP_TLS_START == config.tls.mode);
    testrun(0 == config.timeout.network_timeout_usec);

    config = config_from_string(
        "{\"host\":\"h\",\"tls\":{\"mode\":\"starttls\"}}");
    testrun(OV_LDAP_TLS_START == config.tls.mode);
    testrun(0 == strcmp(config.host, "h"));

    config = config_from_string("{\"host\":\"h\",\"tls\":{\"mode\":\"none\"}}");
    testrun(OV_LDAP_TLS_NONE == config.tls.mode);

    // an unknown mode is not "no TLS" and not the default
    config = config_from_string("{\"host\":\"h\",\"tls\":{\"mode\":\"off\"}}");
    testrun(0 == config.host[0]);
    config = config_from_string("{\"host\":\"h\",\"tls\":{\"mode\":1}}");
    testrun(0 == config.host[0]);

    // timeouts
    config = config_from_string("{\"host\":\"h\",\"timeout\":{\"network\":-1}}");
    testrun(0 == config.host[0]);
    config = config_from_string("{\"host\":\"h\",\"timeout\":{\"network\":0}}");
    testrun(0 == config.host[0]);
    config =
        config_from_string("{\"host\":\"h\",\"timeout\":{\"network\":1e30}}");
    testrun(0 == config.host[0]);
    config =
        config_from_string("{\"host\":\"h\",\"timeout\":{\"network\":\"1\"}}");
    testrun(0 == config.host[0]);

    // strings which are no strings or do not fit
    config = config_from_string("{\"host\":1}");
    testrun(0 == config.host[0]);

    char string[2 * OV_LDAP_USER_DN_TREE] = {0};
    char tree[OV_LDAP_USER_DN_TREE + 1] = {0};

    memset(tree, 'x', OV_LDAP_USER_DN_TREE - 1);
    snprintf(string, sizeof(string), "{\"host\":\"h\",\"user_dn_tree\":\"%s\"}",
             tree);
    config = config_from_string(string);
    testrun(0 == strcmp(config.host, "h"));
    testrun(OV_LDAP_USER_DN_TREE - 1 == strlen(config.user_dn_tree));

    memset(tree, 'x', OV_LDAP_USER_DN_TREE);
    snprintf(string, sizeof(string), "{\"host\":\"h\",\"user_dn_tree\":\"%s\"}",
             tree);
    config = config_from_string(string);
    testrun(0 == config.host[0]);
    testrun(0 == config.user_dn_tree[0]);

    config = config_from_string(
        "{\"host\":\"h\",\"update_time\":\"0123456789012345678901234\"}");
    testrun(0 == config.host[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ldap_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    testrun(!ov_ldap_create((ov_ldap_config){0}));
    testrun(!ov_ldap_create((ov_ldap_config){.loop = loop, .tls.mode = 3}));

    ov_ldap_config config = {.loop = loop};

    // strings without termination are terminated
    memset(config.host, 'h', sizeof(config.host));
    memset(config.pass, 'p', sizeof(config.pass));

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);
    testrun(ov_ldap_cast(ldap));
    testrun(!ov_ldap_cast(loop));
    testrun(!ov_ldap_cast(NULL));

    testrun(sizeof(config.host) - 1 == strlen(ldap->config.host));
    testrun(sizeof(config.pass) - 1 == strlen(ldap->config.pass));

    testrun(OV_LDAP_TLS_START == ldap->config.tls.mode);
    testrun(OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC ==
            ldap->config.timeout.network_timeout_usec);
    testrun(OV_LDAP_DEFAULT_THREADS == ldap->config.threads.num_threads);
    testrun(OV_LDAP_DEFAULT_THREAD_QUEUE_CAPACITY ==
            ldap->config.threads.message_queue_capacity);

    // reconfigure
    testrun(!ov_ldap_reconfigure(NULL, config));
    testrun(!ov_ldap_reconfigure(ldap, (ov_ldap_config){0}));
    testrun(!ov_ldap_reconfigure(ldap,
                                 (ov_ldap_config){.loop = loop, .tls.mode = 7}));
    testrun(sizeof(config.host) - 1 == strlen(ldap->config.host));

    config = (ov_ldap_config){.loop = loop, .host = "other"};
    testrun(ov_ldap_reconfigure(ldap, config));
    testrun(0 == strcmp("other", ldap->config.host));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_ldap_free(NULL));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ldap_connect(void) {

    ov_ldap_config config = {.tls.mode = OV_LDAP_TLS_NONE};

    testrun(!ov_ldap_connect(NULL));

    // no host
    testrun(!ov_ldap_connect(&config));

    /* Nothing which is no host: ldap_unbind_ext_s was called without a
     * handle when the handle was not created, which is an assertion of
     * the library. */

    const char *invalid[] = {"a b", "host/dc=x", "host?x", "host#", "h\nx",
                             "ldap://host", "host,other", "h%20"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(config.host, sizeof(config.host), "%s", invalid[i]);
        testrun(!ov_ldap_connect(&config));
    }

    snprintf(config.host, sizeof(config.host), "localhost");
    config.tls.mode = 3;
    testrun(!ov_ldap_connect(&config));

    // a handle without TLS is not connected yet
    config.tls.mode = OV_LDAP_TLS_NONE;
    snprintf(config.host, sizeof(config.host), "127.0.0.1:1");

    LDAP *ld = ov_ldap_connect(&config);
    testrun(ld);
    testrun(LDAP_SUCCESS == ldap_unbind_ext_s(ld, NULL, NULL));

    snprintf(config.host, sizeof(config.host), "[::1]:1");
    ld = ov_ldap_connect(&config);
    testrun(ld);
    testrun(LDAP_SUCCESS == ldap_unbind_ext_s(ld, NULL, NULL));

    // ldaps: the handle is created, a CA which is set is used
    config.tls.mode = OV_LDAP_TLS_LDAPS;
    snprintf(config.host, sizeof(config.host), "127.0.0.1:1");
    snprintf(config.tls.ca.file, sizeof(config.tls.ca.file), "%s",
             OV_TEST_CERT);

#if defined(__APPLE__)

    /* The LDAP library of macOS cannot be given a CA: a config with one is
     * refused, instead of being used without it. */
    testrun(!ov_ldap_connect(&config));
    memset(config.tls.ca.file, 0, sizeof(config.tls.ca.file));

#endif

    ld = ov_ldap_connect(&config);
    testrun(ld);

#if !defined(__APPLE__)

    char *file = NULL;
    testrun(LDAP_OPT_SUCCESS ==
            ldap_get_option(ld, LDAP_OPT_X_TLS_CACERTFILE, &file));
    testrun(file);
    testrun(0 == strcmp(file, OV_TEST_CERT));
    ldap_memfree(file);

#endif

    int require = -1;
    testrun(LDAP_OPT_SUCCESS ==
            ldap_get_option(ld, LDAP_OPT_X_TLS_REQUIRE_CERT, &require));
    testrun(LDAP_OPT_X_TLS_DEMAND == require);

    void *referrals = NULL;
    testrun(LDAP_OPT_SUCCESS ==
            ldap_get_option(ld, LDAP_OPT_REFERRALS, &referrals));
    testrun(LDAP_OPT_OFF == referrals);

    testrun(LDAP_SUCCESS == ldap_unbind_ext_s(ld, NULL, NULL));

    // StartTLS without a server
    config.tls.mode = OV_LDAP_TLS_START;
    config.timeout.network_timeout_usec = 200 * 1000;
    testrun(!ov_ldap_connect(&config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ldap_authenticate_password(void) {

    static struct fake_server server;
    testrun(fake_server_start(&server));

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap *ldap = ov_ldap_create(test_config(loop, &server));
    testrun(ldap);

    // (1) what is refused without a request

    testrun(!ov_ldap_authenticate_password(NULL, "u", "p", "1", callback));
    testrun(!ov_ldap_authenticate_password(ldap, NULL, "p", "1", callback));
    testrun(!ov_ldap_authenticate_password(ldap, "u", NULL, "1", callback));
    testrun(!ov_ldap_authenticate_password(ldap, "u", "p", NULL, callback));
    testrun(!ov_ldap_authenticate_password(ldap, "", "p", "1", callback));
    testrun(!ov_ldap_authenticate_password(ldap, "u", "p", "", callback));
    testrun(!ov_ldap_authenticate_password(
        ldap, "u", "p", "1", (ov_ldap_auth_callback){.userdata = &res}));

    /* A bind without password is answered with success by a server: no
     * password was the password of everybody. */

    testrun(!ov_ldap_authenticate_password(ldap, "u", "", "1", callback));
    testrun(!check_password(&ldap->config, "u", ""));

    char too_long[OV_LDAP_PASSWORD_MAX + 2] = {0};

    memset(too_long, 'x', OV_LDAP_USER_MAX + 1);
    testrun(!ov_ldap_authenticate_password(ldap, too_long, "p", "1", callback));
    testrun(!ov_ldap_authenticate_password(ldap, "u", "p", too_long, callback));

    memset(too_long, 'x', OV_LDAP_PASSWORD_MAX + 1);
    testrun(!ov_ldap_authenticate_password(ldap, "u", too_long, "1", callback));

    testrun(0 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));
    testrun(!wait_for_result(loop, &res, 100 * 1000));
    testrun(0 == fake_server_connections(&server));

    // (2) granted, the DN which is sent is the DN of the user

    fake_server_set(&server, 0);

    testrun(ov_ldap_authenticate_password(ldap, "john", "secret-password",
                                          "1-2-3", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));

    testrun(1 == res.calls);
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp(res.uuid, "1-2-3"));
    testrun(1 == fake_server_connections(&server));
    testrun(
        fake_server_received(&server, "uid=john,ou=people,dc=openvocs,dc=org"));
    testrun(fake_server_received(&server, "secret-password"));
    testrun(0 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));

    // the longest user and password
    char user[OV_LDAP_USER_MAX + 1] = {0};
    char pass[OV_LDAP_PASSWORD_MAX + 1] = {0};
    memset(user, 'u', OV_LDAP_USER_MAX);
    memset(pass, 'p', OV_LDAP_PASSWORD_MAX);

    testrun(ov_ldap_authenticate_password(ldap, user, pass, "1", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(fake_server_received(&server, user));
    testrun(fake_server_received(&server, pass));

    // without userdata
    testrun(ov_ldap_authenticate_password(
        ldap, "john", "p", "1", (ov_ldap_auth_callback){.callback = cb_result}));
    testrun(1 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));
    testrun(1 == ov_ldap_cancel_userdata(ldap, NULL));

    // (its bind reaches the server anyway, wait until it did)
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 != atomic_load(&AS_DEFAULT_LDAP(ldap) ->in_flight)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        loop->run(loop, 10 * 1000);

    testrun(0 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));

    // (3) a name with parts of a DN stays the name of an entry of the tree

    fake_server_set(&server, 0);

    testrun(ov_ldap_authenticate_password(ldap, "x,ou=admins", "p", "2",
                                          callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(
        fake_server_received(&server, "uid=x\\2Cou\\3Dadmins,ou=people,dc="));
    testrun(!fake_server_received(&server, "uid=x,ou=admins"));

    // a name which is none: rejected, the server is not asked
    int connections = fake_server_connections(&server);

    testrun(ov_ldap_authenticate_password(ldap, "a\nb", "p", "3", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(OV_LDAP_AUTH_REJECTED == res.result);
    testrun(0 == strcmp(res.uuid, "3"));
    testrun(connections == fake_server_connections(&server));

    // (4) rejected by the server (49: invalid credentials)

    fake_server_set(&server, 49);

    testrun(ov_ldap_authenticate_password(ldap, "john", "wrong", "4", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(OV_LDAP_AUTH_REJECTED == res.result);
    testrun(0 == strcmp(res.uuid, "4"));

    // (5) a server which does not answer: an error after the timeout

    fake_server_set(&server, -1);

    uint64_t start = ov_time_get_current_time_usecs();

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "5", callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == res.result);
    testrun(0 == strcmp(res.uuid, "5"));
    testrun(ov_time_get_current_time_usecs() - start >= 400 * 1000);

    /* (5b) a server which stops within its answer: the thread stayed in recv
     * for good. The BindResponse is one of success, but for its end. */

    const uint8_t cut[] = {0x30, 0x0c, 0x02, 0x01, 0x01, 0x61, 0x07, 0x0a};

    for (size_t length = 1; length <= sizeof(cut); length += 7) {

        fake_server_set_raw(&server, cut, length, false);
        start = ov_time_get_current_time_usecs();

        testrun(
            ov_ldap_authenticate_password(ldap, "john", "p", "5b", callback));
        testrun(wait_for_result(loop, &res, 2500 * 1000));
        testrun(OV_LDAP_AUTH_ERROR == res.result);
        testrun(0 == strcmp(res.uuid, "5b"));
        testrun(ov_time_get_current_time_usecs() - start >= 400 * 1000);
    }

    fake_server_set_raw(&server, NULL, 0, false);

    // (6) two requests with the same uuid

    fake_server_set(&server, 0);
    int calls = res.calls;

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "6", callback));
    testrun(!ov_ldap_authenticate_password(ldap, "other", "p", "6", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(!wait_for_result(loop, &res, 200 * 1000));
    testrun(calls + 1 == res.calls);

    // the uuid is free again
    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "6", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));

    testrun(NULL == ov_ldap_free(ldap));

    // (7) no server: an error

    fake_server_stop(&server);

    ov_ldap_config config = test_config(loop, &server);
    ldap = ov_ldap_create(config);
    testrun(ldap);

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "7", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == res.result);
    testrun(0 == strcmp(res.uuid, "7"));

    // a host which is none
    snprintf(config.host, sizeof(config.host), "not a host/");
    testrun(ov_ldap_reconfigure(ldap, config));

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "8", callback));
    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == res.result);
    testrun(0 == strcmp(res.uuid, "8"));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_no_password_without_tls(void) {

    /* The password was sent with ldap:// whatever was configured. Without
     * a TLS session nothing is bound: the server of this test knows no
     * StartTLS, it answers each request with success. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);

    // (1) StartTLS, the default

    config.tls.mode = OV_LDAP_TLS_START;

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    testrun(ov_ldap_authenticate_password(ldap, "john", "secret-password", "1",
                                          callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == res.result);

    testrun(1 == fake_server_connections(&server));

    // the request for StartTLS, and nothing of the bind
    testrun(fake_server_received(&server, "1.3.6.1.4.1.1466.20037"));
    testrun(!fake_server_received(&server, "secret-password"));
    testrun(!fake_server_received(&server, "uid=john"));

    // (2) ldaps

    fake_server_set(&server, 0);

    config.tls.mode = OV_LDAP_TLS_LDAPS;
    testrun(ov_ldap_reconfigure(ldap, config));

    testrun(ov_ldap_authenticate_password(ldap, "john", "secret-password", "2",
                                          callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == res.result);

    testrun(!fake_server_received(&server, "secret-password"));
    testrun(!fake_server_received(&server, "uid=john"));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ldap_cancel_userdata(void) {

    static struct fake_server server;
    testrun(fake_server_start(&server));

    // no answer: the requests are pending for the timeout
    fake_server_set(&server, -1);

    struct result res = {0};
    struct result other = {0};

    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};
    ov_ldap_auth_callback callback_other = {.userdata = &other,
                                            .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap *ldap = ov_ldap_create(test_config(loop, &server));
    testrun(ldap);

    testrun(-1 == ov_ldap_cancel_userdata(NULL, &res));
    testrun(0 == ov_ldap_cancel_userdata(ldap, &res));

    testrun(ov_ldap_authenticate_password(ldap, "a", "p", "1", callback));
    testrun(ov_ldap_authenticate_password(ldap, "b", "p", "2", callback));
    testrun(ov_ldap_authenticate_password(ldap, "c", "p", "3", callback_other));

    /* The userdata is gone before the result is there: its callback was
     * called anyway. */

    testrun(2 == ov_ldap_cancel_userdata(ldap, &res));
    testrun(0 == ov_ldap_cancel_userdata(ldap, &res));
    testrun(1 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));

    testrun(wait_for_result(loop, &other, 5000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == other.result);
    testrun(0 == strcmp(other.uuid, "3"));

    // the results of the cancelled requests arrive and are dropped
    testrun(!wait_for_result(loop, &res, 2500 * 1000));
    testrun(0 == res.calls);
    testrun(1 == other.calls);
    testrun(0 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));

    // freed with requests pending: no callback, nothing left
    testrun(ov_ldap_authenticate_password(ldap, "a", "p", "4", callback));
    testrun(ov_ldap_authenticate_password(ldap, "b", "p", "5", callback));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(0 == res.calls);

    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_queue_full(void) {

    /* The queue to the threads drops its oldest message if it is full:
     * that request never got a result and its callback was kept for ever.
     * No more requests are accepted than the queue is able to keep. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, -1);

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);
    config.threads.num_threads = 1;
    config.threads.message_queue_capacity = 4;

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    size_t accepted = 0;
    size_t refused = 0;

    for (size_t i = 0; i < 20; i++) {

        char uuid[10] = {0};
        snprintf(uuid, sizeof(uuid), "%zu", i);

        if (ov_ldap_authenticate_password(ldap, "john", "p", uuid, callback)) {
            accepted++;
        } else {
            refused++;
        }
    }

    testrun(3 == accepted);
    testrun(17 == refused);
    testrun(3 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));
    testrun(accepted == (size_t)ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));

    // each request which was accepted gets its result
    uint64_t start = ov_time_get_current_time_usecs();

    while (((size_t)res.calls < accepted) &&
           (ov_time_get_current_time_usecs() - start < 20 * 1000 * 1000))
        loop->run(loop, 10 * 1000);

    testrun((size_t)res.calls == accepted);
    testrun(0 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));
    testrun(0 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));

    // and the next ones are accepted again
    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "x", callback));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

int check_user_dn_small_buffers(void) {

    char dn[32] = {0};

    /* "uid=" alone does not fit, and nothing half written is left */

    for (size_t size = 1; size <= 5; size++) {

        memset(dn, 'x', sizeof(dn));
        testrun(!ov_ldap_user_dn(dn, size, "j", "t"));
        testrun(0 == dn[0]);
    }

    // "uid=j,t" and the zero
    memset(dn, 'x', sizeof(dn));
    testrun(!ov_ldap_user_dn(dn, 7, "j", "t"));
    testrun(0 == dn[0]);
    testrun(ov_ldap_user_dn(dn, 8, "j", "t"));
    testrun(0 == strcmp(dn, "uid=j,t"));

    // an escape which does not fit at each of its three characters
    for (size_t size = 5; size <= 9; size++) {

        memset(dn, 'x', sizeof(dn));
        testrun(!ov_ldap_user_dn(dn, size, ",", "t"));
        testrun(0 == dn[0]);
    }

    testrun(ov_ldap_user_dn(dn, 10, ",", "t"));
    testrun(0 == strcmp(dn, "uid=\\2C,t"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_from_value_strings(void) {

    /* Each string of the config which is no string is an error, nothing
     * of the config is used. */

    const char *keys[] = {"host",   "user_dn_tree", "update_time",
                          "role_dn_tree", "user", "domain",
                          "password", "filter"};

    char string[256] = {0};

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {

        snprintf(string, sizeof(string),
                 "{\"timeout\":{\"network\":1000},\"%s\":17}", keys[i]);

        ov_ldap_config config = config_from_string(string);
        testrun(0 == config.timeout.network_timeout_usec);

        snprintf(string, sizeof(string),
                 "{\"timeout\":{\"network\":1000},\"%s\":\"abc\"}", keys[i]);

        config = config_from_string(string);
        testrun(1000 == config.timeout.network_timeout_usec);
    }

    ov_ldap_config config = config_from_string(
        "{\"host\":\"h\",\"tls\":{\"ca\":{\"file\":true}}}");
    testrun(0 == config.host[0]);

    config =
        config_from_string("{\"host\":\"h\",\"tls\":{\"ca\":{\"path\":[]}}}");
    testrun(0 == config.host[0]);

    config = config_from_string(
        "{\"host\":\"h\",\"tls\":{\"ca\":{\"file\":\"/f\",\"path\":\"/p\"}}}");
    testrun(0 == strcmp(config.host, "h"));
    testrun(0 == strcmp(config.tls.ca.file, "/f"));
    testrun(0 == strcmp(config.tls.ca.path, "/p"));

    // strings which do not fit by one character
    char big[1100] = {0};
    char json[1200] = {0};

    const char *big_keys[] = {"user", "domain", "password", "filter"};

    for (size_t i = 0; i < sizeof(big_keys) / sizeof(big_keys[0]); i++) {

        memset(big, 0, sizeof(big));
        memset(big, 'x', 1023);
        snprintf(json, sizeof(json), "{\"host\":\"h\",\"%s\":\"%s\"}",
                 big_keys[i], big);
        config = config_from_string(json);
        testrun(0 == strcmp(config.host, "h"));

        memset(big, 'x', 1024);
        snprintf(json, sizeof(json), "{\"host\":\"h\",\"%s\":\"%s\"}",
                 big_keys[i], big);
        config = config_from_string(json);
        testrun(0 == config.host[0]);
    }

    // roles: true only
    config = config_from_string("{\"host\":\"h\",\"roles\":false}");
    testrun(!config.roles);
    config = config_from_string("{\"host\":\"h\",\"roles\":\"true\"}");
    testrun(!config.roles);
    config = config_from_string("{\"host\":\"h\",\"roles\":true}");
    testrun(config.roles);

    // the limits of the timeout: one usec up to an hour
    config = config_from_string("{\"host\":\"h\",\"timeout\":{\"network\":1}}");
    testrun(1 == config.timeout.network_timeout_usec);
    config = config_from_string(
        "{\"host\":\"h\",\"timeout\":{\"network\":3600000000}}");
    testrun(3600000000ULL == config.timeout.network_timeout_usec);
    config = config_from_string(
        "{\"host\":\"h\",\"timeout\":{\"network\":3600000001}}");
    testrun(0 == config.host[0]);
    config =
        config_from_string("{\"host\":\"h\",\"timeout\":{\"network\":0.5}}");
    testrun(0 == config.host[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_create_limits(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_loop *other_loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(other_loop);

    testrun(!ov_ldap_create((ov_ldap_config){.loop = loop, .tls.mode = -1}));

    /* what is set is kept, within the limits */

    ov_ldap_config config = {.loop = loop,
                             .tls.mode = OV_LDAP_TLS_NONE,
                             .timeout.network_timeout_usec = 1234,
                             .threads.num_threads = 2,
                             .threads.lock_timeout_usecs = 5000,
                             .threads.message_queue_capacity = 1,
                             .threads.disable_to_loop_queue = true};

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    testrun(1234 == ldap->config.timeout.network_timeout_usec);
    testrun(2 == ldap->config.threads.num_threads);
    testrun(5000 == ldap->config.threads.lock_timeout_usecs);
    testrun(2 == ldap->config.threads.message_queue_capacity);
    testrun(!ldap->config.threads.disable_to_loop_queue);
    testrun(OV_LDAP_TLS_NONE == ldap->config.tls.mode);

    /* The smallest queue keeps one request: one slot stays free. There is
     * no host, the request which was accepted is rejected. */

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    testrun(ov_ldap_authenticate_password(ldap, "u", "p", "1", callback));
    testrun(!ov_ldap_authenticate_password(ldap, "u", "p", "2", callback));
    testrun(1 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));

    testrun(wait_for_result(loop, &res, 3000 * 1000));
    testrun(1 == res.calls);
    testrun(OV_LDAP_AUTH_ERROR == res.result);
    testrun(0 == strcmp(res.uuid, "1"));
    testrun(0 == ov_dict_count(AS_DEFAULT_LDAP(ldap)->store));
    testrun(0 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));

    /* reconfigure: the limits are the ones of create */

    config.threads.num_threads = 100;
    config.threads.message_queue_capacity = 100000;

    testrun(ov_ldap_reconfigure(ldap, config));
    testrun(64 == ldap->config.threads.num_threads);
    testrun(65536 == ldap->config.threads.message_queue_capacity);
    testrun(!ldap->config.threads.disable_to_loop_queue);

    // some other loop, or a mode which is none: nothing is changed
    ov_ldap_config refused = config;
    refused.loop = other_loop;
    snprintf(refused.host, sizeof(refused.host), "refused");

    testrun(!ov_ldap_reconfigure(ldap, refused));
    testrun(0 == ldap->config.host[0]);
    testrun(loop == ldap->config.loop);

    refused.loop = loop;
    refused.tls.mode = -1;
    testrun(!ov_ldap_reconfigure(ldap, refused));
    testrun(0 == ldap->config.host[0]);
    testrun(OV_LDAP_TLS_NONE == ldap->config.tls.mode);

    /* An ov_ldap of some other implementation is not touched. */

    ov_ldap foreign = *ldap;
    foreign.type = 0x7fff;

    testrun(&foreign == ov_ldap_free(&foreign));
    testrun(!ov_ldap_authenticate_password(&foreign, "u", "p", "1", callback));
    testrun(!ov_ldap_reconfigure(&foreign, config));
    testrun(-1 == ov_ldap_cancel_userdata(&foreign, &res));
    testrun(1 == res.calls);

    // without its functions
    foreign = (ov_ldap){.magic_byte = OV_LDAP_MAGIC_BYTE};
    testrun(&foreign == ov_ldap_free(&foreign));
    testrun(!ov_ldap_authenticate_password(&foreign, "u", "p", "1", callback));
    testrun(!ov_ldap_reconfigure(&foreign, config));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(other_loop));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_reconfigure_with_pending_request(void) {

    /* The config is read by the threads: it is not changed while a
     * request is with them. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, -1);

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);
    config.timeout.network_timeout_usec = 300 * 1000;

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    ov_ldap_config changed = config;
    snprintf(changed.user_dn_tree, sizeof(changed.user_dn_tree), "ou=changed");

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "1", callback));

    testrun(!ov_ldap_reconfigure(ldap, changed));
    testrun(0 == strcmp(ldap->config.user_dn_tree,
                        "ou=people,dc=openvocs,dc=org"));

    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_ERROR == res.result);
    testrun(0 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));

    // done: changed now, and used for the next request
    testrun(ov_ldap_reconfigure(ldap, changed));
    testrun(0 == strcmp(ldap->config.user_dn_tree, "ou=changed"));

    fake_server_set(&server, 0);

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "2", callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(fake_server_received(&server, "uid=john,ou=changed"));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct other_thread_call {
    ov_ldap *ldap;
    ov_ldap_config config;
    ov_ldap_auth_callback callback;
    bool authenticated;
    bool reconfigured;
};

static void *call_from_other_thread(void *arg) {

    struct other_thread_call *call = arg;

    call->authenticated = ov_ldap_authenticate_password(
        call->ldap, "john", "p", "other", call->callback);
    call->reconfigured = ov_ldap_reconfigure(call->ldap, call->config);

    return NULL;
}

int check_loop_thread_only(void) {

    /* Reconfigure and authenticate are for the loop thread only: from
     * another one they raced with the loop (the check for pending requests
     * and the change of the config, the timer of the loop). Refused once
     * the loop thread is known: when a callback of the loop ran. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);
    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "1", callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_GRANTED == res.result);

    ov_ldap_config changed = config;
    snprintf(changed.user_dn_tree, sizeof(changed.user_dn_tree), "ou=changed");

    struct other_thread_call call = {
        .ldap = ldap, .config = changed, .callback = callback};

    pthread_t other;
    testrun(0 == pthread_create(&other, NULL, call_from_other_thread, &call));
    testrun(0 == pthread_join(other, NULL));

    testrun(!call.authenticated);
    testrun(!call.reconfigured);
    testrun(0 == strcmp(ldap->config.user_dn_tree,
                        "ou=people,dc=openvocs,dc=org"));
    testrun(0 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));

    // the loop thread still may
    testrun(ov_ldap_reconfigure(ldap, changed));
    testrun(0 == strcmp(ldap->config.user_dn_tree, "ou=changed"));
    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "2", callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp("2", res.uuid));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_loop_thread_from_create(void) {

    /* The thread which creates the instance is the loop thread: other
     * threads are refused from the first call on. They were let through
     * until a callback of the loop had run, the first request of all. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);
    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    ov_ldap_config changed = config;
    snprintf(changed.user_dn_tree, sizeof(changed.user_dn_tree), "ou=changed");

    struct other_thread_call call = {
        .ldap = ldap, .config = changed, .callback = callback};

    pthread_t other;
    testrun(0 == pthread_create(&other, NULL, call_from_other_thread, &call));
    testrun(0 == pthread_join(other, NULL));

    testrun(!call.authenticated);
    testrun(!call.reconfigured);
    testrun(0 == strcmp(ldap->config.user_dn_tree,
                        "ou=people,dc=openvocs,dc=org"));
    testrun(0 == atomic_load(&AS_DEFAULT_LDAP(ldap)->in_flight));
    testrun(OV_TIMER_INVALID == AS_DEFAULT_LDAP(ldap)->parked_retry_timer);

    // the creating thread may
    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "1", callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp("1", res.uuid));
    testrun(ov_ldap_reconfigure(ldap, changed));
    testrun(0 == strcmp(ldap->config.user_dn_tree, "ou=changed"));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* fills the queue to the loop with messages which are no results */
static size_t fill_queue_to_loop(ov_thread_loop *thread_loop) {

    size_t queued = 0;

    for (; queued < 100; queued++) {

        ov_thread_message *generic =
            ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);

        if (!generic)
            break;

        if (!ov_thread_loop_send_message(thread_loop, generic,
                                         OV_RECEIVER_EVENT_LOOP)) {
            ov_thread_message_free(generic);
            break;
        }
    }

    return queued;
}

/* a request as impl_authenticate_password hands it to the threads */
static AuthMessage *pending_request(Ldap *impl, const char *uuid,
                                    uint64_t request_id, struct result *res) {

    StoredCallback *stored = calloc(1, sizeof(StoredCallback));
    char *key = strdup(uuid);
    AuthMessage *auth = auth_message_create(uuid, "john", "p");

    if (!stored || !key || !auth) {
        free(stored);
        free(key);
        ov_thread_message_free((ov_thread_message *)auth);
        return NULL;
    }

    stored->cb =
        (ov_ldap_auth_callback){.userdata = res, .callback = cb_result};
    stored->request_id = request_id;

    pthread_mutex_lock(&impl->store_lock);
    bool set = ov_dict_set(impl->store, key, stored, NULL);
    pthread_mutex_unlock(&impl->store_lock);

    if (!set) {
        free(stored);
        free(key);
        ov_thread_message_free((ov_thread_message *)auth);
        return NULL;
    }

    auth->request_id = request_id;
    atomic_fetch_add(&impl->in_flight, 1);
    auth->in_flight = &impl->in_flight;

    return auth;
}

int check_result_with_full_queue_to_loop(void) {

    /* The loop does not take the result (its queue is full for longer than
     * the thread waits): the result was dropped and the callback never
     * called, though each accepted request gets one. It is kept now and
     * sent as soon as the loop takes messages again. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);
    config.threads.num_threads = 1;
    config.threads.message_queue_capacity = 4;

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    Ldap *impl = AS_DEFAULT_LDAP(ldap);
    testrun(impl);

    size_t queued = fill_queue_to_loop(impl->thread_loop);
    testrun(0 < queued);
    testrun(100 > queued);

    AuthMessage *auth = pending_request(impl, "kept", 7, &res);
    testrun(auth);

    // as the thread does: the password is checked, the result is not taken
    testrun(handle_thread_message(impl->thread_loop, &auth->public));
    testrun(0 == res.calls);

    // still pending, still counted
    testrun(1 == ov_dict_count(impl->store));
    testrun(1 == atomic_load(&impl->in_flight));
    testrun(!ov_ldap_authenticate_password(
        ldap, "john", "p", "kept",
        (ov_ldap_auth_callback){.userdata = &res, .callback = cb_result}));

    // the loop runs again: the callback is called, once, with the result
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(1 == res.calls);
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp("kept", res.uuid));

    for (size_t i = 0; i < 10; i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == res.calls);
    testrun(0 == ov_dict_count(impl->store));
    testrun(0 == atomic_load(&impl->in_flight));
    testrun(NULL == impl->parked.first);

    /* Freed with a result which was never taken: no callback, nothing
     * left behind */

    queued = fill_queue_to_loop(impl->thread_loop);
    testrun(0 < queued);

    auth = pending_request(impl, "never", 8, &res);
    testrun(auth);
    testrun(handle_thread_message(impl->thread_loop, &auth->public));
    testrun(NULL != impl->parked.first);

    testrun(NULL == ov_ldap_free(ldap));
    testrun(1 == res.calls);

    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parked_result_without_message(void) {

    /* A result is parked, and nothing is on its way to the loop (the loop
     * refused it for another reason than a full queue): it waited for the
     * result of the next request, whenever that came. The loop looks for
     * it by itself now - with a timer which is set while requests are in
     * flight only: it fired twice a second for the lifetime. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);
    config.threads.num_threads = 1;

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    Ldap *impl = AS_DEFAULT_LDAP(ldap);
    testrun(impl);

    // nothing is in flight: no timer
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);

    // fired with nothing in flight: not set again
    testrun(cb_parked_retry(OV_TIMER_INVALID, impl));
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);

    /* (1) a request sets the timer, which stays as long as the request is
     * in flight */

    testrun(ov_ldap_authenticate_password(
        ldap, "john", "p", "first",
        (ov_ldap_auth_callback){.userdata = &res, .callback = cb_result}));

    uint32_t timer = impl->parked_retry_timer;
    testrun(OV_TIMER_INVALID != timer);

    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(1 == res.calls);
    testrun(0 == atomic_load(&impl->in_flight));

    /* The timer is fired by hand from here on (the one of the loop is
     * removed before), nothing depends on the time it takes. */

    if (OV_TIMER_INVALID != impl->parked_retry_timer)
        testrun(ov_event_loop_timer_unset(loop, impl->parked_retry_timer,
                                          NULL));

    testrun(cb_parked_retry(timer, impl));
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);

    /* (2) a result the loop refuses with nothing in its queue (no loop is
     * what refuses here): kept by result_keep, sent by the timer */

    AuthMessage *auth = pending_request(impl, "parked", 7, &res);
    testrun(auth);
    auth->result = OV_LDAP_AUTH_GRANTED;

    // as impl_authenticate_password does for a request it accepted
    parked_retry_arm(impl);
    timer = impl->parked_retry_timer;
    testrun(OV_TIMER_INVALID != timer);

    // armed once
    parked_retry_arm(impl);
    testrun(timer == impl->parked_retry_timer);

    result_keep(impl, NULL, auth);

    testrun(auth == impl->parked.first);
    testrun(auth == impl->parked.last);
    testrun(1 == atomic_load(&impl->in_flight));

    // no message is on its way: the loop has nothing to do
    for (size_t i = 0; i < 3; i++)
        loop->run(loop, 0);
    testrun(1 == res.calls);

    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    testrun(cb_parked_retry(timer, impl));

    // sent to the loop, and still in flight: the timer goes on
    testrun(NULL == impl->parked.first);
    testrun(NULL == impl->parked.last);
    testrun(OV_TIMER_INVALID != impl->parked_retry_timer);

    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(2 == res.calls);
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp("parked", res.uuid));
    testrun(0 == atomic_load(&impl->in_flight));

    // done: the next time it fires is the last one
    timer = impl->parked_retry_timer;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    testrun(cb_parked_retry(timer, impl));
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);

    /* (3) freed with the timer set: the loop runs on without it */

    auth = pending_request(impl, "never", 8, &res);
    testrun(auth);
    parked_retry_arm(impl);
    testrun(OV_TIMER_INVALID != impl->parked_retry_timer);
    result_keep(impl, NULL, auth);

    testrun(NULL == ov_ldap_free(ldap));

    for (size_t i = 0; i < 3; i++)
        loop->run(loop, IMPL_PARKED_RETRY_USEC / 2);

    testrun(2 == res.calls);

    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Set once, before a thread waits for a timer: it reads loop->timer.set */
static atomic_bool no_timers = false;
static uint32_t (*timer_set_of_loop)(ov_event_loop *, uint64_t, void *,
                                     bool (*)(uint32_t, void *)) = NULL;

static uint32_t timer_or_none(ov_event_loop *self, uint64_t usec, void *data,
                              bool (*callback)(uint32_t id, void *data)) {

    if (atomic_load(&no_timers))
        return OV_TIMER_INVALID;

    return timer_set_of_loop(self, usec, data, callback);
}

int check_parked_result_without_timer(void) {

    /* The loop has no timer when the request is made: its result was parked
     * until the next request. The timer is set as soon as there is one. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);
    timer_set_of_loop = loop->timer.set;
    loop->timer.set = timer_or_none;

    ov_ldap_config config = test_config(loop, &server);
    config.threads.num_threads = 1;

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    Ldap *impl = AS_DEFAULT_LDAP(ldap);
    testrun(impl);

    AuthMessage *auth = pending_request(impl, "parked", 7, &res);
    testrun(auth);
    auth->result = OV_LDAP_AUTH_GRANTED;

    atomic_store(&no_timers, true);
    parked_retry_arm(impl);
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);
    result_keep(impl, NULL, auth);
    testrun(auth == impl->parked.first);

    // no further request
    atomic_store(&no_timers, false);
    testrun(wait_for_result(loop, &res, 10000 * 1000));
    testrun(1 == res.calls);
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp("parked", res.uuid));

    // freed while the timer waits for the loop: it is not called any more
    ov_event_loop_timer_unset(loop, impl->parked_retry_timer, NULL);
    impl->parked_retry_timer = OV_TIMER_INVALID;

    auth = pending_request(impl, "never", 8, &res);
    testrun(auth);
    atomic_store(&no_timers, true);
    parked_retry_arm(impl);
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);
    result_keep(impl, NULL, auth);
    testrun(NULL == ov_ldap_free(ldap));
    atomic_store(&no_timers, false);

    for (size_t i = 0; i < 3; i++)
        loop->run(loop, IMPL_PARKED_RETRY_USEC / 2);

    testrun(1 == res.calls);

    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool start_threads_fails(ov_thread_loop *thread_loop) {

    UNUSED(thread_loop);
    return false;
}

int check_reconfigure_threads_do_not_start(void) {

    /* The threads do not start again after a reconfigure: a request was
     * accepted, went into a queue nobody reads, and its callback was never
     * called. It is refused now, and the threads are tried again with
     * each request. */

    static struct fake_server server;
    testrun(fake_server_start(&server));
    fake_server_set(&server, 0);

    struct result res = {0};
    ov_ldap_auth_callback callback = {.userdata = &res, .callback = cb_result};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap_config config = test_config(loop, &server);

    ov_ldap *ldap = ov_ldap_create(config);
    testrun(ldap);

    Ldap *impl = AS_DEFAULT_LDAP(ldap);
    testrun(impl);
    testrun(!impl->threads_down);

    ov_ldap_config changed = config;
    snprintf(changed.user_dn_tree, sizeof(changed.user_dn_tree), "ou=changed");

    impl_start_threads = start_threads_fails;

    testrun(!ov_ldap_reconfigure(ldap, changed));

    // the config which was in use stays
    testrun(0 == strcmp(ldap->config.user_dn_tree,
                        "ou=people,dc=openvocs,dc=org"));
    testrun(impl->threads_down);

    // no thread: refused, nothing kept, no timer
    testrun(!ov_ldap_authenticate_password(ldap, "john", "p", "1", callback));
    testrun(0 == ov_dict_count(impl->store));
    testrun(0 == atomic_load(&impl->in_flight));
    testrun(OV_TIMER_INVALID == impl->parked_retry_timer);
    testrun(impl->threads_down);
    testrun(0 == res.calls);

    // the threads start again: the request is taken and answered
    impl_start_threads = ov_thread_loop_start_threads;

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "2", callback));
    testrun(!impl->threads_down);
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(1 == res.calls);
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp("2", res.uuid));
    testrun(fake_server_received(&server, "uid=john,ou=people"));

    /* Down again, and a reconfigure which works brings them back */

    impl_start_threads = start_threads_fails;
    testrun(!ov_ldap_reconfigure(ldap, changed));
    testrun(impl->threads_down);

    impl_start_threads = ov_thread_loop_start_threads;
    testrun(ov_ldap_reconfigure(ldap, changed));
    testrun(!impl->threads_down);
    testrun(0 == strcmp(ldap->config.user_dn_tree, "ou=changed"));

    testrun(ov_ldap_authenticate_password(ldap, "john", "p", "3", callback));
    testrun(wait_for_result(loop, &res, 5000 * 1000));
    testrun(2 == res.calls);
    testrun(fake_server_received(&server, "uid=john,ou=changed"));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_messages(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_ldap *ldap = ov_ldap_create(
        (ov_ldap_config){.loop = loop, .tls.mode = OV_LDAP_TLS_NONE});
    testrun(ldap);

    Ldap *impl = AS_DEFAULT_LDAP(ldap);
    testrun(impl);

    struct result res = {0};

    /* the message of a request */

    AuthMessage *auth = auth_message_create("uuid-1", "user", "pass");
    testrun(auth);
    testrun(0 == strcmp(auth->uuid, "uuid-1"));
    testrun(0 == strcmp(auth->user, "user"));
    testrun(0 == strcmp(auth->pass, "pass"));
    testrun(OV_LDAP_AUTH_REJECTED == auth->result);
    testrun(auth == auth_message_cast(&auth->public));

    testrun(NULL == auth_message_cast(NULL));

    auth->public.magic_bytes = 0x1234;
    testrun(NULL == auth_message_cast(&auth->public));
    auth->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;

    ov_thread_message *generic =
        ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);
    testrun(generic);
    testrun(NULL == auth_message_cast(generic));

    // some other message is not freed as a request
    testrun(generic == auth_message_free(generic));
    testrun(NULL == auth_message_free(NULL));

    // freed: the request is no longer counted
    atomic_size_t counter;
    atomic_init(&counter, 3);
    auth->in_flight = &counter;
    testrun(NULL == auth_message_free(&auth->public));
    testrun(2 == atomic_load(&counter));

    /* messages which are no request are refused by both sides (and
     * freed by the handler, if it is given a loop) */

    testrun(!handle_thread_message(NULL, generic));
    testrun(!handle_thread_message(impl->thread_loop, NULL));
    testrun(!handle_thread_message(impl->thread_loop, generic));

    testrun(!handle_loop_message(NULL, NULL));
    testrun(!handle_loop_message(impl->thread_loop, NULL));

    generic = ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);
    testrun(generic);
    testrun(!handle_loop_message(impl->thread_loop, generic));

    /* The result of a request: the callback of this very request is
     * called once. A result of some earlier request with the same uuid
     * (cancelled, the uuid used again) is dropped. */

    StoredCallback *stored = calloc(1, sizeof(StoredCallback));
    testrun(stored);
    stored->cb = (ov_ldap_auth_callback){.userdata = &res,
                                         .callback = cb_result};
    stored->request_id = 5;

    pthread_mutex_lock(&impl->store_lock);
    testrun(ov_dict_set(impl->store, strdup("uuid-1"), stored, NULL));
    pthread_mutex_unlock(&impl->store_lock);

    // unknown uuid
    auth = auth_message_create("uuid-2", "user", "pass");
    testrun(auth);
    auth->request_id = 5;
    auth->result = OV_LDAP_AUTH_GRANTED;
    testrun(handle_loop_message(impl->thread_loop, &auth->public));
    testrun(0 == res.calls);
    testrun(1 == ov_dict_count(impl->store));

    // the uuid of the request, but an older one
    auth = auth_message_create("uuid-1", "user", "pass");
    testrun(auth);
    auth->request_id = 4;
    auth->result = OV_LDAP_AUTH_GRANTED;
    testrun(handle_loop_message(impl->thread_loop, &auth->public));
    testrun(0 == res.calls);
    testrun(1 == ov_dict_count(impl->store));

    // the request
    auth = auth_message_create("uuid-1", "user", "pass");
    testrun(auth);
    auth->request_id = 5;
    auth->result = OV_LDAP_AUTH_GRANTED;
    atomic_store(&impl->in_flight, 1);
    auth->in_flight = &impl->in_flight;
    testrun(handle_loop_message(impl->thread_loop, &auth->public));
    testrun(1 == res.calls);
    testrun(OV_LDAP_AUTH_GRANTED == res.result);
    testrun(0 == strcmp(res.uuid, "uuid-1"));
    testrun(0 == ov_dict_count(impl->store));
    testrun(0 == atomic_load(&impl->in_flight));

    // and its result again: nobody is called twice
    auth = auth_message_create("uuid-1", "user", "pass");
    testrun(auth);
    auth->request_id = 5;
    testrun(handle_loop_message(impl->thread_loop, &auth->public));
    testrun(1 == res.calls);

    // rejected
    stored = calloc(1, sizeof(StoredCallback));
    testrun(stored);
    stored->cb = (ov_ldap_auth_callback){.userdata = &res,
                                         .callback = cb_result};
    stored->request_id = 9;

    pthread_mutex_lock(&impl->store_lock);
    testrun(ov_dict_set(impl->store, strdup("uuid-3"), stored, NULL));
    pthread_mutex_unlock(&impl->store_lock);

    auth = auth_message_create("uuid-3", "user", "pass");
    testrun(auth);
    auth->request_id = 9;
    auth->result = OV_LDAP_AUTH_REJECTED;
    testrun(handle_loop_message(impl->thread_loop, &auth->public));
    testrun(2 == res.calls);
    testrun(OV_LDAP_AUTH_REJECTED == res.result);
    testrun(0 == strcmp(res.uuid, "uuid-3"));

    testrun(NULL == ov_ldap_free(ldap));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_password_answers(void) {

    /* Whatever is no BindResponse with success is no password which was
     * checked. */

    static struct fake_server server;
    testrun(fake_server_start(&server));

    ov_ldap_config config = test_config(NULL, &server);

    testrun(!check_password(NULL, "john", "p"));
    testrun(!check_password(&config, NULL, "p"));
    testrun(!check_password(&config, "john", NULL));
    testrun(0 == fake_server_connections(&server));

    // no tree of the users: no DN, the server is not asked
    ov_ldap_config no_tree = config;
    no_tree.user_dn_tree[0] = 0;
    testrun(OV_LDAP_AUTH_ERROR == check_password(&no_tree, "john", "p"));
    testrun(0 == fake_server_connections(&server));

    // a host which is not terminated is none
    ov_ldap_config no_host = config;
    memset(no_host.host, 'h', sizeof(no_host.host));
    testrun(!ov_ldap_connect(&no_host));
    testrun(OV_LDAP_AUTH_ERROR == check_password(&no_host, "john", "p"));
    testrun(0 == fake_server_connections(&server));

    // success, with the timeout which is used if none is set
    fake_server_set(&server, 0);
    config.timeout.network_timeout_usec = 0;
    testrun(OV_LDAP_AUTH_GRANTED ==
            check_password(&config, "john", "secret"));
    testrun(1 == fake_server_connections(&server));
    testrun(fake_server_received(&server, "uid=john,ou=people"));
    testrun(fake_server_received(&server, "secret"));

    config.timeout.network_timeout_usec = 500 * 1000;

    // result codes which are no success
    int codes[] = {1, 7, 8, 10, 11, 19, 32, 48, 49, 50, 51, 53, 80};

    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {

        fake_server_set(&server, codes[i]);
        // (of the user: no such object, inappropriate authentication, invalid
        // credentials, insufficient access, locked or deactivated. Any other
        // one: nothing checked)
        testrun(((32 == codes[i]) || (48 == codes[i]) || (49 == codes[i]) ||
                 (50 == codes[i]) || (19 == codes[i]) || (53 == codes[i]))
                    ? (OV_LDAP_AUTH_REJECTED ==
                       check_password(&config, "john", "secret"))
                    : (OV_LDAP_AUTH_ERROR ==
                       check_password(&config, "john", "secret")));
    }

    /* Success, but of a search: the message id is the one of the bind */

    const uint8_t search_done[] = {0x30, 0x0c, 0x02, 0x01, 0x01, 0x65, 0x07,
                                   0x0a, 0x01, 0x00, 0x04, 0x00, 0x04, 0x00};

    int connections = fake_server_connections(&server);

    fake_server_set_raw(&server, search_done, sizeof(search_done), false);
    testrun(OV_LDAP_AUTH_ERROR == check_password(&config, "john", "secret"));
    testrun(connections + 1 == fake_server_connections(&server));

    /* A BindResponse without content */

    const uint8_t empty_response[] = {0x30, 0x05, 0x02, 0x01,
                                      0x01, 0x61, 0x00};

    fake_server_set_raw(&server, empty_response, sizeof(empty_response), false);
    testrun(OV_LDAP_AUTH_ERROR == check_password(&config, "john", "secret"));

    /* Something which is no LDAP at all */

    const uint8_t garbage[] = {'H', 'T', 'T', 'P', '/', '1', '.', '1', ' ',
                               '2', '0', '0', ' ', 'O', 'K', '\r', '\n'};

    fake_server_set_raw(&server, garbage, sizeof(garbage), false);
    testrun(OV_LDAP_AUTH_ERROR == check_password(&config, "john", "secret"));

    /* The connection is closed without answer */

    uint64_t start = ov_time_get_current_time_usecs();

    fake_server_set_raw(&server, NULL, 0, true);
    testrun(OV_LDAP_AUTH_ERROR == check_password(&config, "john", "secret"));

    // (not the timeout)
    testrun(ov_time_get_current_time_usecs() - start < 400 * 1000);

    // and the server is still usable
    fake_server_set_raw(&server, NULL, 0, false);
    fake_server_set(&server, 0);
    testrun(OV_LDAP_AUTH_GRANTED ==
            check_password(&config, "john", "secret"));

    fake_server_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_connect_ca_path(void) {

    ov_ldap_config config = {.tls.mode = OV_LDAP_TLS_LDAPS};
    snprintf(config.host, sizeof(config.host), "127.0.0.1:1");
    snprintf(config.tls.ca.path, sizeof(config.tls.ca.path), "/tmp");

    LDAP *ld = ov_ldap_connect(&config);

#if defined(__APPLE__)

    /* As the file of the CA: the library of macOS cannot be given a
     * directory of CAs, such a config is refused. */
    testrun(!ld);

#else

    testrun(ld);

    char *path = NULL;
    testrun(LDAP_OPT_SUCCESS ==
            ldap_get_option(ld, LDAP_OPT_X_TLS_CACERTDIR, &path));
    testrun(path);
    testrun(0 == strcmp(path, "/tmp"));
    ldap_memfree(path);

    testrun(LDAP_SUCCESS == ldap_unbind_ext_s(ld, NULL, NULL));

#endif

    // the path is not used without TLS
    config.tls.mode = OV_LDAP_TLS_NONE;
    ld = ov_ldap_connect(&config);
    testrun(ld);

    int version = 0;
    testrun(LDAP_OPT_SUCCESS ==
            ldap_get_option(ld, LDAP_OPT_PROTOCOL_VERSION, &version));
    testrun(LDAP_VERSION3 == version);

    struct timeval *timeout = NULL;
    testrun(LDAP_OPT_SUCCESS ==
            ldap_get_option(ld, LDAP_OPT_NETWORK_TIMEOUT, &timeout));
    testrun(timeout);
    testrun(OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC / 1000000 == timeout->tv_sec);
    ldap_memfree(timeout);

    testrun(LDAP_SUCCESS == ldap_unbind_ext_s(ld, NULL, NULL));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_ldap_user_dn);
    testrun_test(test_ov_ldap_config_from_value);
    testrun_test(test_ov_ldap_create);
    testrun_test(test_ov_ldap_connect);
    testrun_test(test_ov_ldap_authenticate_password);
    testrun_test(check_no_password_without_tls);
    testrun_test(test_ov_ldap_cancel_userdata);
    testrun_test(check_queue_full);
    testrun_test(check_user_dn_small_buffers);
    testrun_test(check_config_from_value_strings);
    testrun_test(check_create_limits);
    testrun_test(check_reconfigure_with_pending_request);
    testrun_test(check_loop_thread_only);
    testrun_test(check_loop_thread_from_create);
    testrun_test(check_messages);
    testrun_test(check_result_with_full_queue_to_loop);
    testrun_test(check_parked_result_without_message);
    testrun_test(check_parked_result_without_timer);
    testrun_test(check_reconfigure_threads_do_not_start);
    testrun_test(check_password_answers);
    testrun_test(check_connect_ca_path);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
