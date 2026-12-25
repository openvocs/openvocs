/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_socket_config_test.c
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        Unit tests for ov_socket_config.c.

        ------------------------------------------------------------------------
*/
#include "ov_socket_config.c"
#include <ov_test/ov_test.h>

#include <signal.h>
#include <sys/wait.h>

#include "../include/ov_event_loop.h"

#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif


/* A path for a local socket in a directory of its own: one left behind by a
 * run of another user failed the test */
static bool local_socket_path(char *dir, size_t dir_size, char *path,
                              size_t path_size) {

    snprintf(dir, dir_size, "/tmp/ov_socket_test_XXXXXX");
    if (!mkdtemp(dir))
        return false;

    int n = snprintf(path, path_size, "%s/socket", dir);
    return (0 < n) && ((size_t)n < path_size);
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_configuration_from_value(void) {

    ov_value *value = ov_value_object();

    ov_socket_configuration empty;
    memset(&empty, 0, sizeof(empty));

    ov_socket_configuration config =
        ov_socket_configuration_from_value(value, empty);

    testrun(config.host[0] == 0);
    testrun(config.port == 0);
    testrun(config.type == NETWORK_TRANSPORT_TYPE_ERROR);

    testrun(ov_value_object_set(value, "host", ov_value_string("localhost")));

    config = ov_socket_configuration_from_value(value, empty);

    testrun(0 == strncmp(config.host, "localhost", strlen("localhost")));
    testrun(config.port == 0);
    testrun(config.type == NETWORK_TRANSPORT_TYPE_ERROR);

    testrun(ov_value_object_set(value, "port", ov_value_number(123)));

    config = ov_socket_configuration_from_value(value, empty);

    testrun(0 == strncmp(config.host, "localhost", strlen("localhost")));
    testrun(config.port == 123);
    testrun(config.type == NETWORK_TRANSPORT_TYPE_ERROR);

    testrun(ov_value_object_set(value, "type", ov_value_string("TCP")));

    config = ov_socket_configuration_from_value(value, empty);

    testrun(0 == strncmp(config.host, "localhost", strlen("localhost")));
    testrun(config.port == 123);
    testrun(config.type == TCP);

    testrun(ov_value_clear(value));

    config = ov_socket_configuration_from_value(value, empty);

    testrun(config.host[0] == 0);
    testrun(config.port == 0);
    testrun(config.type == NETWORK_TRANSPORT_TYPE_ERROR);

    config = ov_socket_configuration_from_value(
        value,
        (ov_socket_configuration){.host = "0.0.0.0", .port = 222, .type = UDP});

    testrun(0 == strncmp(config.host, "0.0.0.0", strlen("0.0.0.0")));
    testrun(config.port == 222);
    testrun(config.type == UDP);

    config = ov_socket_configuration_from_value(
        value,
        (ov_socket_configuration){.host = "0.0.0.0", .port = 222, .type = UDP});

    // check overrule by object

    testrun(ov_value_object_set(value, "host", ov_value_string("localhost")));

    config = ov_socket_configuration_from_value(
        value,
        (ov_socket_configuration){.host = "0.0.0.0", .port = 222, .type = UDP});

    testrun(0 == strncmp(config.host, "localhost", strlen("localhost")));
    testrun(config.port == 222);
    testrun(config.type == UDP);

    testrun(ov_value_object_set(value, "type", ov_value_string("TCP")));
    testrun(ov_value_object_set(value, "port", ov_value_number(123)));

    config = ov_socket_configuration_from_value(
        value,
        (ov_socket_configuration){.host = "0.0.0.0", .port = 222, .type = UDP});

    testrun(0 == strncmp(config.host, "localhost", strlen("localhost")));
    testrun(config.port == 123);
    testrun(config.type == TCP);

    ov_value_free(value);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_configuration_to_value(void) {

    ov_value *value = NULL;

    ov_socket_configuration config;
    memset(&config, 0, sizeof(config));

    testrun(!ov_socket_configuration_to_value(config, NULL));
    testrun(!ov_socket_configuration_to_value(config, &value));

    testrun(!ov_socket_configuration_to_value(config, &value));
    config.type = UDP;

    testrun(ov_socket_configuration_to_value(config, &value));
    testrun(value);
    testrun(ov_value_is_null(ov_value_pointer_get(value, "/host")));
    testrun(0 == ov_value_get_number(ov_value_pointer_get(value, "/port")));
    testrun(0 ==
            strncmp(ov_value_get_string(ov_value_pointer_get(value, "/type")), "UDP", 3));

    config.port = 123;
    config.type = DTLS;
    strcat(config.host, "localhost");

    testrun(ov_socket_configuration_to_value(config, &value));
    testrun(value);
    testrun(0 == strncmp(ov_value_get_string(ov_value_pointer_get(value, "/host")),
                         "localhost", strlen("localhost")));
    testrun(123 == ov_value_get_number(ov_value_pointer_get(value, "/port")));
    testrun(0 == strncmp(ov_value_get_string(ov_value_pointer_get(value, "/type")),
                         "DTLS", 4));

    memset(config.host, 0, OV_HOST_NAME_MAX);
    config.port = 63333;
    config.type = TLS;
    strcat(config.host, "::");

    testrun(ov_socket_configuration_to_value(config, &value));
    testrun(value);
    testrun(0 ==
            strncmp(ov_value_get_string(ov_value_pointer_get(value, "/host")), "::", 2));
    testrun(63333 == ov_value_get_number(ov_value_pointer_get(value, "/port")));
    testrun(0 ==
            strncmp(ov_value_get_string(ov_value_pointer_get(value, "/type")), "TLS", 3));

    ov_value_free(value);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_transport_from_string(void) {

    testrun(UDP == ov_socket_transport_from_string("UDP"));
    testrun(TCP == ov_socket_transport_from_string("TCP"));
    testrun(TLS == ov_socket_transport_from_string("TLS"));
    testrun(DTLS == ov_socket_transport_from_string("DTLS"));
    testrun(LOCAL == ov_socket_transport_from_string("LOCAL"));
    testrun(UDP == ov_socket_transport_from_string("udp"));
    testrun(UDP == ov_socket_transport_from_string("Udp"));
    testrun(UDP == ov_socket_transport_from_string("uDP"));
    testrun(TCP == ov_socket_transport_from_string("tcp"));
    testrun(TLS == ov_socket_transport_from_string("TLs"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_configuration_equals(void) {

    ov_socket_configuration cfg1 = {0};
    ov_socket_configuration cfg2 = {0};

    testrun(ov_socket_configuration_equals(cfg1, cfg2));

    cfg1.port = 1245;

    testrun(!ov_socket_configuration_equals(cfg1, cfg2));

    cfg2.port = 1245;

    testrun(ov_socket_configuration_equals(cfg1, cfg2));

    cfg1.type = UDP;
    cfg2.type = TCP;

    testrun(!ov_socket_configuration_equals(cfg1, cfg2));

    cfg2.type = UDP;

    testrun(ov_socket_configuration_equals(cfg1, cfg2));

    strcpy(cfg1.host, "jormungandr");

    testrun(!ov_socket_configuration_equals(cfg1, cfg2));

    strcpy(cfg2.host, cfg1.host);

    testrun(ov_socket_configuration_equals(cfg1, cfg2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_transport_parse_string(void) {

    testrun(UDP == ov_socket_transport_parse_string("UDP", 3));
    testrun(TCP == ov_socket_transport_parse_string("TCP", 3));
    testrun(TLS == ov_socket_transport_parse_string("TLS", 3));
    testrun(DTLS == ov_socket_transport_parse_string("DTLS", 4));
    testrun(LOCAL == ov_socket_transport_parse_string("LOCAL", 5));

    testrun(UDP == ov_socket_transport_parse_string("uDp", 3));
    testrun(TCP == ov_socket_transport_parse_string("Tcp", 3));
    testrun(TLS == ov_socket_transport_parse_string("tlS", 3));
    testrun(DTLS == ov_socket_transport_parse_string("DTlS", 4));
    testrun(LOCAL == ov_socket_transport_parse_string("LocAL", 5));

    testrun(UDP == ov_socket_transport_parse_string("uDp1", 3));
    testrun(TCP == ov_socket_transport_parse_string("Tcp2", 3));
    testrun(TLS == ov_socket_transport_parse_string("tlS3", 3));
    testrun(DTLS == ov_socket_transport_parse_string("DTlS4", 4));
    testrun(LOCAL == ov_socket_transport_parse_string("LocAL5", 5));

    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("uDp1", 4));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("Tcp2", 2));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("tlS3", 4));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("DTlS4", 5));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("LocAL5", 6));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_transport_to_string(void) {

    testrun(0 == strncmp(ov_socket_transport_to_string(UDP), "UDP", 3));
    testrun(0 == strncmp(ov_socket_transport_to_string(TCP), "TCP", 3));
    testrun(0 == strncmp(ov_socket_transport_to_string(TLS), "TLS", 3));
    testrun(0 == strncmp(ov_socket_transport_to_string(DTLS), "DTLS", 4));
    testrun(0 == strncmp(ov_socket_transport_to_string(LOCAL), "LOCAL", 5));
    testrun(!ov_socket_transport_to_string(NETWORK_TRANSPORT_TYPE_ERROR));
    testrun(!ov_socket_transport_to_string(NETWORK_TRANSPORT_TYPE_OOB));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_socket_data_to_string(void) {

    testrun(!ov_socket_data_to_string(0, 0, 0));

    char buf[OV_HOST_NAME_MAX + 10] = {0};

    testrun(!ov_socket_data_to_string(buf, 0, 0));
    testrun(!ov_socket_data_to_string(0, sizeof(buf), 0));
    testrun(ov_socket_data_to_string(buf, sizeof(buf), 0));

    testrun(0 == strcmp(buf, "INVALID_SOCKET"));

    ov_socket_data sd = {
        .port = 15,
    };

    testrun(!ov_socket_data_to_string(0, 0, &sd));
    testrun(!ov_socket_data_to_string(buf, 0, &sd));
    testrun(ov_socket_data_to_string(buf, sizeof(buf), &sd));

    testrun(0 == strcmp(buf, "UNKNOWN_HOST:15"));

    testrun(ov_socket_data_to_string(buf, 5, &sd));
    testrun(0 == strcmp(buf, "UNKN"));

    strcpy(sd.host, "ABC");

    testrun(ov_socket_data_to_string(buf, sizeof(buf), &sd));

    testrun(0 == strcmp(buf, "ABC:15"));

    testrun(ov_socket_data_to_string(buf, 5, &sd));
    testrun(0 == strcmp(buf, "ABC:"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_log_error_with_config(void) {

    ov_socket_configuration config;
    memset(&config, 0, sizeof(config));
    ov_socket_error err = {0};

    testrun(ov_socket_log_error_with_config(config, err));

    // with some items
    strcat(config.host, "localhost");
    config.port = 123;
    config.type = UDP;

    err.err = 123;
    err.gai = 123;

    testrun(ov_socket_log_error_with_config(config, err));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_log(void) {

    ov_socket_configuration config;
    memset(&config, 0, sizeof(config));

    testrun(!ov_socket_log(-1, "test"));
    testrun(!ov_socket_log(-1, NULL));

    config = (ov_socket_configuration){.type = TCP, .host = "localhost"};

    int server = ov_socket_create(config, false, NULL);
    testrun(-1 != server);

    testrun(ov_socket_log(server, NULL));
    testrun(ov_socket_log(server, "test"));
    testrun(ov_socket_log(server, "test %i %i %i", 1, 2, 3));

    testrun(ov_socket_get_config(server, &config, NULL, NULL));
    int client = ov_socket_create(config, true, NULL);
    // without a client accept waits forever
    testrun(-1 != client);
    int socket = accept(server, NULL, NULL);

    testrun(ov_socket_log(socket, NULL));
    testrun(ov_socket_log(socket, "test"));
    testrun(ov_socket_log(socket, "test %i %i %i", 1, 2, 3));

    close(socket);
    close(client);
    close(server);

    config = (ov_socket_configuration){.type = LOCAL};
    char dir[64] = {0};
    testrun(
        local_socket_path(dir, sizeof(dir), config.host, sizeof(config.host)));

    server = ov_socket_create(config, false, NULL);

    int x = 1;
    char *abc = "abc";
    double d = -1.234;
    uint64_t hex = 0xdeadface;

    testrun(ov_socket_log(server, NULL));
    testrun(ov_socket_log(server, "test"));
    testrun(ov_socket_log(server, "test %i %s %f %#" PRIx64, x, abc, d, hex));
    client = ov_socket_create(config, true, NULL);

    testrun(ov_socket_log(server, NULL));
    testrun(ov_socket_log(server, "test"));
    testrun(ov_socket_log(server, "test %i %s %f %#" PRIx64, x, abc, d, hex));

    close(client);
    close(server);
    testrun(0 == unlink(config.host));
    testrun(0 == rmdir(dir));

    unlink("localhost");
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_configuration_list(void) {

    ov_list *list = ov_socket_configuration_list();
    ov_list *copy = NULL;

    testrun(list);
    testrun(list->config.item.free == socket_configuration_free);
    testrun(list->config.item.clear == socket_configuration_clear);
    testrun(list->config.item.copy == socket_configuration_copy);
    testrun(list->config.item.dump == socket_configuration_dump);

    ov_socket_configuration *config =
        calloc(1, sizeof(ov_socket_configuration));

    strcat(config->host, "test");
    config->port = 1234;
    config->type = UDP;

    testrun(ov_list_push(list, config));
    testrun(ov_list_dump(stdout, list));
    testrun(ov_list_copy((void **)&copy, list));
    testrun(1 == ov_list_count(copy));

    testrun(ov_list_clear(list));
    testrun(ov_list_is_empty(list));

    testrun(NULL == ov_list_free(list));
    testrun(NULL == ov_list_free(copy));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
int test_ov_socket_config_from_args(void){



        char *args[] = { "name", "--udp" };

        ov_socket_configuration config = ov_socket_config_from_args(2, args);
        testrun(     UDP == config.type);
        testrun(       0 == config.port);
        testrun(       0 == strncmp("0.0.0.0", config.host,
strlen(config.host)));

        args[0] = "name";
        args[1] = "-t";

        config = ov_socket_config_from_args(2, args);
        testrun(     TCP == config.type);
        testrun(       0 == config.port);
        testrun(       0 == strncmp("0.0.0.0", config.host,
strlen(config.host)));

        args[0] = "name";
        args[1] = "--dtls";
        args[2] = "--port";
        args[3] = "12345";
        args[2] = "--host";
        args[3] = "127.0.0.1";

        config = ov_socket_config_from_args(4, args);
        testrun(    DTLS == config.type);
        testrun(   12345 == config.port);
        testrun(       0 == strncmp("127.0.0.1", config.host,
strlen(config.host)));


        return testrun_log_success();
}
*/

/*----------------------------------------------------------------------------*/


static int test_ov_socket_state_to_value(void) {

    ov_value *jval = ov_socket_state_to_value((ov_socket_state){0});
    testrun(0 != jval);

    jval = ov_value_free(jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_transport_names(void) {

    testrun(0 == strcmp("tcp", ov_socket_transport_to_string_lower(TCP)));
    testrun(0 == strcmp("udp", ov_socket_transport_to_string_lower(UDP)));
    testrun(0 == strcmp("tls", ov_socket_transport_to_string_lower(TLS)));
    testrun(0 == strcmp("dtls", ov_socket_transport_to_string_lower(DTLS)));
    testrun(0 == strcmp("local", ov_socket_transport_to_string_lower(LOCAL)));
    testrun(NULL ==
            ov_socket_transport_to_string_lower(NETWORK_TRANSPORT_TYPE_ERROR));
    testrun(NULL ==
            ov_socket_transport_to_string_lower(NETWORK_TRANSPORT_TYPE_OOB));

    testrun(0 == strcmp("TCP", ov_socket_transport_to_string(TCP)));
    testrun(0 == strcmp("UDP", ov_socket_transport_to_string(UDP)));
    testrun(0 == strcmp("TLS", ov_socket_transport_to_string(TLS)));
    testrun(0 == strcmp("DTLS", ov_socket_transport_to_string(DTLS)));
    testrun(0 == strcmp("LOCAL", ov_socket_transport_to_string(LOCAL)));
    testrun(NULL == ov_socket_transport_to_string(NETWORK_TRANSPORT_TYPE_ERROR));
    testrun(NULL == ov_socket_transport_to_string(NETWORK_TRANSPORT_TYPE_OOB));

    // the lower name is the name, each one is read back
    for (ov_socket_transport i = NETWORK_TRANSPORT_TYPE_ERROR + 1;
         i < NETWORK_TRANSPORT_TYPE_OOB; i++) {

        const char *upper = ov_socket_transport_to_string(i);
        const char *lower = ov_socket_transport_to_string_lower(i);

        testrun(upper);
        testrun(lower);
        testrun(0 == strcasecmp(upper, lower));
        testrun(0 != strcmp(upper, lower));

        testrun(i == ov_socket_transport_from_string(upper));
        testrun(i == ov_socket_transport_from_string(lower));
        testrun(i == ov_socket_transport_parse_string(upper, strlen(upper)));
        testrun(i == ov_socket_transport_parse_string(lower, strlen(lower)));

        // a start of a name is none
        testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
                ov_socket_transport_parse_string(upper, strlen(upper) - 1));
    }

    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_from_string(NULL));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string(NULL, 3));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("TCP", 0));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("XYZ", 3));

    // the name within a longer string
    testrun(TLS == ov_socket_transport_parse_string("TLSX", 3));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_parse_string("TLSX", 4));
    testrun(DTLS == ov_socket_transport_parse_string("dtls/1.2", 4));
    testrun(LOCAL == ov_socket_transport_parse_string("Local ", 5));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_configuration_from_value_invalid(void) {

    const ov_socket_configuration defaults = {
        .type = UDP, .host = "default", .port = 4444};

    ov_socket_configuration config = {0};

    // no object
    config = ov_socket_configuration_from_value(NULL, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    ov_value *value = ov_value_string("tcp");
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));
    value = ov_value_free(value);

    value = ov_value_array();
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));
    value = ov_value_free(value);

    // nothing set: the defaults
    value = ov_value_object();
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    // all set
    testrun(ov_value_object_set(value, "type", ov_value_string("tls")));
    testrun(ov_value_object_set(value, "host", ov_value_string("a.b.c")));
    testrun(ov_value_object_set(value, "port", ov_value_number(65535)));

    config = ov_socket_configuration_from_value(value, defaults);
    testrun(TLS == config.type);
    testrun(0 == strcmp("a.b.c", config.host));
    testrun(65535 == config.port);

    // one item which is wrong: all are the defaults

    // ... the type
    testrun(ov_value_object_set(value, "type", ov_value_string("tlsx")));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "type", ov_value_number(1)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "type", ov_value_string("")));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "type", ov_value_string("DTLS")));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(DTLS == config.type);
    testrun(0 == strcmp("a.b.c", config.host));

    // ... the host
    testrun(ov_value_object_set(value, "host", ov_value_number(1)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "host", ov_value_null()));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    char name[OV_HOST_NAME_MAX + 1] = {0};
    memset(name, 'h', OV_HOST_NAME_MAX);

    testrun(ov_value_object_set(value, "host", ov_value_string(name)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    // the longest name
    name[OV_HOST_NAME_MAX - 1] = 0;
    testrun(ov_value_object_set(value, "host", ov_value_string(name)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(DTLS == config.type);
    testrun(65535 == config.port);
    testrun(OV_HOST_NAME_MAX - 1 == strlen(config.host));
    testrun(0 == strcmp(name, config.host));

    testrun(ov_value_object_set(value, "host", ov_value_string("")));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(DTLS == config.type);
    // (the default is overwritten from its start)
    testrun(0 == config.host[0]);

    // ... the port
    testrun(ov_value_object_set(value, "port", ov_value_string("80")));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "port", ov_value_true()));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "port", ov_value_number(-1)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "port", ov_value_number(65536)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "port", ov_value_number(80.5)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    testrun(ov_value_object_set(value, "port", ov_value_double(1e300)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(ov_socket_configuration_equals(config, defaults));

    ov_value *infinite = ov_value_double(INFINITY);

    if (infinite) {
        testrun(ov_value_object_set(value, "port", infinite));
        config = ov_socket_configuration_from_value(value, defaults);
        testrun(ov_socket_configuration_equals(config, defaults));
    }

    ov_value *nan_value = ov_value_double(NAN);

    if (nan_value) {
        testrun(ov_value_object_set(value, "port", nan_value));
        config = ov_socket_configuration_from_value(value, defaults);
        testrun(ov_socket_configuration_equals(config, defaults));
    }

    testrun(ov_value_object_set(value, "port", ov_value_number(0)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(DTLS == config.type);
    testrun(0 == config.port);

    testrun(ov_value_object_set(value, "port", ov_value_double(8080.0)));
    config = ov_socket_configuration_from_value(value, defaults);
    testrun(8080 == config.port);

    value = ov_value_free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_configuration_to_value_cases(void) {

    ov_socket_configuration config = {
        .type = TLS, .host = "example", .port = 443};

    testrun(!ov_socket_configuration_to_value(config, NULL));

    // created
    ov_value *value = NULL;
    testrun(ov_socket_configuration_to_value(config, &value));
    testrun(ov_value_is_object(value));
    testrun(3 == ov_value_object_count(value));
    testrun(0 == strcmp("example", ov_value_get_string(
                                       ov_value_object_get(value, "host"))));
    testrun(0 == strcmp("TLS", ov_value_get_string(
                                   ov_value_object_get(value, "type"))));
    testrun(443 == ov_value_get_number(ov_value_object_get(value, "port")));

    // ... and read back
    ov_socket_configuration read =
        ov_socket_configuration_from_value(value, (ov_socket_configuration){0});
    testrun(ov_socket_configuration_equals(config, read));

    // an object given is used, what it held is gone
    testrun(ov_value_object_set(value, "other", ov_value_true()));
    testrun(4 == ov_value_object_count(value));

    ov_value *given = value;

    config = (ov_socket_configuration){.type = UDP, .port = 0};
    testrun(ov_socket_configuration_to_value(config, &value));
    testrun(given == value);
    testrun(3 == ov_value_object_count(value));
    testrun(!ov_value_object_has(value, "other"));

    // no host is null
    testrun(ov_value_object_has(value, "host"));
    testrun(ov_value_is_null(ov_value_object_get(value, "host")));
    testrun(0 == strcmp("UDP", ov_value_get_string(
                                   ov_value_object_get(value, "type"))));
    testrun(ov_value_is_number(ov_value_object_get(value, "port")));
    testrun(0 == ov_value_get_number(ov_value_object_get(value, "port")));

    // no transport: an object given is kept, but no config
    config = (ov_socket_configuration){.host = "example", .port = 1};
    testrun(!ov_socket_configuration_to_value(config, &value));
    testrun(given == value);
    testrun(ov_value_is_object(value));
    testrun(!ov_value_object_has(value, "type"));

    value = ov_value_free(value);

    // ... and none is created
    testrun(!ov_socket_configuration_to_value(config, &value));
    testrun(NULL == value);

    config.type = NETWORK_TRANSPORT_TYPE_OOB;
    testrun(!ov_socket_configuration_to_value(config, &value));
    testrun(NULL == value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_socket_data_values(void) {

    testrun(NULL == ov_socket_data_to_value(NULL));

    // no host is null
    ov_socket_data data = {0};

    ov_value *value = ov_socket_data_to_value(&data);
    testrun(ov_value_is_object(value));
    testrun(2 == ov_value_object_count(value));
    testrun(ov_value_is_null(ov_value_object_get(value, OV_KEY_HOST)));
    testrun(ov_value_is_number(ov_value_object_get(value, OV_KEY_PORT)));
    testrun(0 == ov_value_get_number(ov_value_object_get(value, OV_KEY_PORT)));

    // ... which is no host when read
    ov_socket_data read = ov_socket_data_from_value(value);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);
    value = ov_value_free(value);

    strcpy(data.host, "192.168.1.1");
    data.port = 65535;

    value = ov_socket_data_to_value(&data);
    testrun(ov_value_is_object(value));
    testrun(0 == strcmp("192.168.1.1", ov_value_get_string(ov_value_object_get(
                                           value, OV_KEY_HOST))));
    testrun(65535 ==
            ov_value_get_number(ov_value_object_get(value, OV_KEY_PORT)));

    read = ov_socket_data_from_value(value);
    testrun(0 == strcmp("192.168.1.1", read.host));
    testrun(65535 == read.port);

    // reading: a port which is none clears the host as well
    testrun(ov_value_object_set(value, OV_KEY_PORT, ov_value_number(65536)));
    read = ov_socket_data_from_value(value);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);

    testrun(ov_value_object_set(value, OV_KEY_PORT, ov_value_number(-1)));
    read = ov_socket_data_from_value(value);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);

    testrun(ov_value_object_set(value, OV_KEY_PORT, ov_value_number(1.5)));
    read = ov_socket_data_from_value(value);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);

    testrun(ov_value_object_set(value, OV_KEY_PORT, ov_value_string("12")));
    read = ov_socket_data_from_value(value);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);

    testrun(ov_value_object_set(value, OV_KEY_PORT, ov_value_number(12)));
    read = ov_socket_data_from_value(value);
    testrun(0 == strcmp("192.168.1.1", read.host));
    testrun(12 == read.port);

    // without port
    testrun(ov_value_object_del(value, OV_KEY_PORT));
    read = ov_socket_data_from_value(value);
    testrun(0 == strcmp("192.168.1.1", read.host));
    testrun(0 == read.port);

    // a host which does not fit
    char name[OV_HOST_NAME_MAX + 1] = {0};
    memset(name, 'h', OV_HOST_NAME_MAX);

    testrun(ov_value_object_set(value, OV_KEY_HOST, ov_value_string(name)));
    testrun(ov_value_object_set(value, OV_KEY_PORT, ov_value_number(12)));
    read = ov_socket_data_from_value(value);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);

    name[OV_HOST_NAME_MAX - 1] = 0;
    testrun(ov_value_object_set(value, OV_KEY_HOST, ov_value_string(name)));
    read = ov_socket_data_from_value(value);
    testrun(0 == strcmp(name, read.host));
    testrun(12 == read.port);

    value = ov_value_free(value);

    read = ov_socket_data_from_value(NULL);
    testrun(0 == read.host[0]);
    testrun(0 == read.port);

    // as string
    char buffer[100] = {0};

    testrun(!ov_socket_data_to_string(NULL, sizeof(buffer), &data));
    testrun(!ov_socket_data_to_string(buffer, 0, &data));
    testrun(0 == buffer[0]);

    testrun(ov_socket_data_to_string(buffer, sizeof(buffer), &data));
    testrun(0 == strcmp("192.168.1.1:65535", buffer));

    testrun(ov_socket_data_to_string(buffer, sizeof(buffer), NULL));
    testrun(0 == strcmp("INVALID_SOCKET", buffer));

    data.host[0] = 0;
    data.port = 7;
    testrun(ov_socket_data_to_string(buffer, sizeof(buffer), &data));
    testrun(0 == strcmp("UNKNOWN_HOST:7", buffer));

    // cut, and terminated
    memset(buffer, 'x', sizeof(buffer));
    testrun(ov_socket_data_to_string(buffer, 8, &data));
    testrun(0 == strcmp("UNKNOWN", buffer));
    testrun('x' == buffer[8]);

    memset(buffer, 'x', sizeof(buffer));
    testrun(ov_socket_data_to_string(buffer, 8, NULL));
    testrun(0 == strcmp("INVALID", buffer));
    testrun('x' == buffer[8]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_socket_log_cases(void) {

    // no socket: logged without addresses
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    testrun(!ov_socket_log(-1, "message %i", 1));
    testrun(ov_socket_log(fds[0], "message %i", 1));
    testrun(ov_socket_log(fds[0], NULL));

    close(fds[0]);
    close(fds[1]);

    // UDP, not connected and connected
    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};

    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);
    testrun(ov_socket_log(udp, "not connected"));
    testrun(ov_socket_log(udp, NULL));

    testrun(ov_socket_get_config(udp, &config, NULL, NULL));
    int peer = ov_socket_create(config, true, NULL);
    testrun(-1 < peer);
    testrun(ov_socket_log(peer, "connected to %s:%i", config.host,
                          config.port));

    close(peer);
    close(udp);

    // IPv6
    config = (ov_socket_configuration){.type = UDP, .host = "::1"};
    udp = ov_socket_create(config, false, NULL);

    if (-1 < udp) {
        testrun(ov_socket_log(udp, "IPv6"));
        close(udp);
    }

    // a local socket, listener and client
    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));

    config = (ov_socket_configuration){.type = LOCAL};
    snprintf(config.host, sizeof(config.host), "%s/s", dir);

    int server = ov_socket_create(config, false, NULL);
    testrun(-1 < server);
    testrun(ov_socket_log(server, "listener"));

    int client = ov_socket_create(config, true, NULL);
    testrun(-1 < client);
    testrun(ov_socket_log(client, "client"));
    testrun(ov_socket_log(client, NULL));

    // a message longer than the buffer for it is cut
    char *message = calloc(1, 2 * OV_SOCKET_MSG_MAX);
    testrun(message);
    memset(message, 'm', (2 * OV_SOCKET_MSG_MAX) - 1);
    testrun(ov_socket_log(client, "%s", message));
    free(message);

    close(client);
    close(server);
    testrun(0 == unlink(config.host));
    testrun(0 == rmdir(dir));

    // errors
    config = (ov_socket_configuration){
        .type = TCP, .host = "127.0.0.1", .port = 1};

    testrun(ov_socket_log_error_with_config(
        config, (ov_socket_error){.err = ECONNREFUSED}));
    testrun(ov_socket_log_error_with_config(
        config, (ov_socket_error){.gai = EAI_NONAME}));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_configuration_list_functions(void) {

    // free
    testrun(NULL == socket_configuration_free(NULL));

    ov_socket_configuration *item = calloc(1, sizeof(ov_socket_configuration));
    testrun(item);
    testrun(NULL == socket_configuration_free(item));

    // clear
    testrun(!socket_configuration_clear(NULL));

    ov_socket_configuration config = {
        .type = DTLS, .host = "some.host", .port = 4711};

    testrun(socket_configuration_clear(&config));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR == config.type);
    testrun(0 == config.port);

    for (size_t i = 0; i < sizeof(config.host); i++)
        testrun(0 == config.host[i]);

    // copy
    config = (ov_socket_configuration){
        .type = DTLS, .host = "some.host", .port = 4711};

    void *copy = NULL;

    testrun(NULL == socket_configuration_copy(NULL, NULL));
    testrun(NULL == socket_configuration_copy(NULL, &config));
    testrun(NULL == socket_configuration_copy(&copy, NULL));
    testrun(NULL == copy);

    // ... to a new one
    testrun(socket_configuration_copy(&copy, &config));
    testrun(copy);
    testrun(copy != &config);
    testrun(ov_socket_configuration_equals(
        config, *(ov_socket_configuration *)copy));

    // ... over one given
    void *given = copy;
    config = (ov_socket_configuration){.type = TCP, .host = "other", .port = 1};

    testrun(given == socket_configuration_copy(&copy, &config));
    testrun(given == copy);
    testrun(ov_socket_configuration_equals(
        config, *(ov_socket_configuration *)copy));
    testrun(0 == strcmp("other", ((ov_socket_configuration *)copy)->host));

    copy = socket_configuration_free(copy);

    // dump
    testrun(!socket_configuration_dump(NULL, NULL));
    testrun(!socket_configuration_dump(stdout, NULL));
    testrun(!socket_configuration_dump(NULL, &config));

    FILE *file = tmpfile();
    testrun(file);

    testrun(socket_configuration_dump(file, &config));

    char buffer[200] = {0};
    rewind(file);
    testrun(0 < fread(buffer, 1, sizeof(buffer) - 1, file));
    fclose(file);

    char expect[200] = {0};
    snprintf(expect, sizeof(expect), "HOST:PORT | type other:1 | %i", TCP);
    testrun(0 == strcmp(expect, buffer));

    // a list keeps copies of its own
    ov_list *list = ov_socket_configuration_list();
    testrun(list);

    item = calloc(1, sizeof(ov_socket_configuration));
    testrun(item);
    *item = config;
    testrun(ov_list_push(list, item));

    ov_list *copied = NULL;
    testrun(ov_list_copy((void **)&copied, list));
    testrun(1 == ov_list_count(copied));

    ov_socket_configuration *first = ov_list_get(copied, 1);
    testrun(first);
    testrun(first != item);
    testrun(ov_socket_configuration_equals(config, *first));

    testrun(NULL == ov_list_free(list));
    testrun(NULL == ov_list_free(copied));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_socket_state_values(void) {

    ov_socket_state state = {
        .peer = {.type = TCP, .host = "10.0.0.1", .port = 1},
        .local = {.type = TLS, .host = "10.0.0.2", .port = 2},
        .connected = true,
    };

    ov_value *value = ov_socket_state_to_value(state);
    testrun(ov_value_is_object(value));
    testrun(3 == ov_value_object_count(value));
    testrun(ov_value_is_true(ov_value_object_get(value, OV_KEY_CONNECTION)));

    ov_value *peer = ov_value_object_get(value, OV_KEY_PEER);
    ov_value *local = ov_value_object_get(value, OV_KEY_LOCAL);

    testrun(0 == strcmp("10.0.0.1",
                        ov_value_get_string(ov_value_object_get(peer, "host"))));
    testrun(1 == ov_value_get_number(ov_value_object_get(peer, "port")));
    testrun(0 == strcmp("TCP",
                        ov_value_get_string(ov_value_object_get(peer, "type"))));

    testrun(0 == strcmp("10.0.0.2", ov_value_get_string(
                                        ov_value_object_get(local, "host"))));
    testrun(2 == ov_value_get_number(ov_value_object_get(local, "port")));
    testrun(0 == strcmp("TLS", ov_value_get_string(
                                   ov_value_object_get(local, "type"))));

    value = ov_value_free(value);

    // not connected
    state.connected = false;
    value = ov_socket_state_to_value(state);
    testrun(3 == ov_value_object_count(value));
    testrun(ov_value_is_false(ov_value_object_get(value, OV_KEY_CONNECTION)));
    value = ov_value_free(value);

    // a side without transport: not connected, and no sides
    state.connected = true;
    state.peer.type = NETWORK_TRANSPORT_TYPE_ERROR;

    value = ov_socket_state_to_value(state);
    testrun(ov_value_is_object(value));
    testrun(1 == ov_value_object_count(value));
    testrun(ov_value_is_false(ov_value_object_get(value, OV_KEY_CONNECTION)));
    testrun(!ov_value_object_has(value, OV_KEY_PEER));
    testrun(!ov_value_object_has(value, OV_KEY_LOCAL));
    value = ov_value_free(value);

    state.peer.type = TCP;
    state.local.type = NETWORK_TRANSPORT_TYPE_ERROR;

    value = ov_socket_state_to_value(state);
    testrun(1 == ov_value_object_count(value));
    testrun(ov_value_is_false(ov_value_object_get(value, OV_KEY_CONNECTION)));
    value = ov_value_free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN(
    "ov_socket_config",
    test_ov_socket_configuration_from_value,
    test_ov_socket_configuration_to_value,
    test_ov_socket_transport_from_string,
    test_ov_socket_configuration_equals,
    test_ov_socket_transport_parse_string,
    test_ov_socket_transport_to_string,
    test_ov_socket_data_to_string,
    test_ov_socket_log_error_with_config,
    test_ov_socket_log,
    test_ov_socket_configuration_list,
    test_ov_socket_state_to_value,
    check_transport_names,
    check_configuration_from_value_invalid,
    check_configuration_to_value_cases,
    check_socket_data_values,
    check_socket_log_cases,
    check_configuration_list_functions,
    check_socket_state_values);
