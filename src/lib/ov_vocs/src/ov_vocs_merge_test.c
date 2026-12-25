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
        @file           ov_vocs_merge_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "ov_vocs_merge.c"

#include <ov_log/ov_log_forward.h>
#include <ov_test/ov_test.h>

// the DB for tests is not part of the library
#include "../../ov_vocs_db/src/ov_vocs_test_db.c"

#include <stdio.h>
#include <unistd.h>

#define PASSWORD_FILE "/tmp/ov_vocs_merge_test_password"

#define WAIT(condition)                                                        \
    do {                                                                       \
        for (size_t i = 0; (i < 1000) && !(condition); i++)                    \
            ov_event_loop_run(loop, 10000);                                    \
        testrun(condition);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

/* Some ov_cc_merge */
typedef struct Service {

    const char *protocol; // told with register, NULL: none

    ov_app *app;
    int socket;

    size_t registered;
    size_t refused;
    size_t merges; // number of "merges" received
    ov_value *last;

} Service;

static void send_event(Service *service, const char *event, const char *id,
                       ov_value *active) {

    ov_value *msg = ov_value_api_message_create(event, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    if (id) set(par, OV_KEY_ID, ov_value_string(id));
    if (active) set(par, OV_KEY_ACTIVE, active);
    if (service->protocol && (0 == strcmp(event, OV_KEY_REGISTER)))
        set(par, OV_APP_PROTOCOL_KEY, ov_value_string(service->protocol));
    ov_app_send(service->app, service->socket, msg);
    ov_value_free(msg);
}

static void service_connected(void *userdata, int socket) {

    Service *service = userdata;
    service->socket = socket;
    send_event(service, OV_KEY_REGISTER, NULL, NULL);
}

static void service_closed(void *userdata, int socket) {

    Service *service = userdata;
    if (socket == service->socket) service->socket = -1;
}

static void service_event(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(socket);

    Service *service = userdata;
    ov_value_free(service->last);
    service->last = ov_value_clone(input);

    if (0 == strcmp(name, OV_KEY_MERGES))
        service->merges++;
    else if (ov_value_api_get_error_code(input))
        service->refused++;
    else
        service->registered++;
}

static bool service_open(Service *service, ov_event_loop *loop, ov_io *io,
                         ov_socket_configuration socket) {

    *service = (Service){.socket = -1};
    service->app = ov_app_create((ov_app_config){
        .loop = loop,
        .io = io,
        .events_in_loop = true,
        .peer.login_path = PASSWORD_FILE,
        .callbacks.userdata = service,
        .callbacks.connected = service_connected,
        .callbacks.close = service_closed});

    if (!service->app ||
        !ov_app_register(service->app, OV_KEY_REGISTER, service,
                         service_event) ||
        !ov_app_register(service->app, OV_KEY_MERGES, service, service_event))
        return false;

    ov_app_open_connection(
        service->app,
        (ov_io_socket_config){.socket = socket, .auto_reconnect = true});
    return true;
}

/* Messages logged about the version of a merge service */
static size_t protocol_told(void) {

    size_t count = 0;
    ov_log_entry *list = ov_log_forward_take(10000, SIZE_MAX);

    for (const ov_log_entry *entry = list; entry; entry = entry->next)
        if (strstr(entry->message, "merge service") &&
            strstr(entry->message, "of the protocol"))
            count++;

    ov_log_entry_free(list);
    return count;
}

static void service_close(Service *service) {

    service->app = ov_app_free(service->app);
    service->last = ov_value_free(service->last);
}

/*----------------------------------------------------------------------------*/

static void cb_changed(void *userdata) { (*(size_t *)userdata)++; }

static bool set_group(ov_vocs_db *db, const char *loop, const char *host) {

    ov_value *group = NULL;
    const bool ok =
        ov_socket_configuration_to_value(
            (ov_socket_configuration){.host = "", .port = 23458, .type = UDP},
            &group) &&
        set(group, "host", ov_value_string(host)) &&
        ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, loop,
                                     OV_KEY_MULTICAST, group);
    ov_value_free(group);
    return ok;
}

/* Whether the string (or bool) at path of the merges is value */
static bool shows(ov_vocs_merge *self, const char *path, const char *value) {

    ov_value *all = ov_vocs_merge_to_value(self);
    const ov_value *found = ov_value_pointer_get(all, path);
    const char *string = ov_value_get_string(found);

    const bool ok = string ? (0 == strcmp(string, value))
                           : (ov_value_is_true(found)
                                  ? (0 == strcmp("true", value))
                                  : (ov_value_is_false(found) &&
                                     (0 == strcmp("false", value))));
    ov_value_free(all);
    return ok;
}

static size_t count(ov_vocs_merge *self) {

    ov_value *all = ov_vocs_merge_to_value(self);
    size_t number =
        ov_value_array_count(ov_value_object_get(all, OV_KEY_MERGES));
    ov_value_free(all);
    return number;
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_merge_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"socket\":{\"host\":\"127.0.0.1\",\"port\":40001,\"type\":\"TCP\"},"
        "\"password\":{\"path\":\"/some/file\"},\"plaintext\":true}");

    ov_vocs_merge_config config = ov_vocs_merge_config_from_value(val);
    testrun(0 == strcmp("127.0.0.1", config.listener.socket.host));
    testrun(40001 == config.listener.socket.port);
    testrun(0 == strcmp("/some/file", config.password.path));
    testrun(config.plaintext);

    // too long: not cut to the name of another file
    char path[PATH_MAX + 10] = {0};
    memset(path, 'x', sizeof(path) - 1);
    testrun(set(ov_value_object_get(val, "password"), "path",
                ov_value_string(path)));
    config = ov_vocs_merge_config_from_value(val);
    testrun(0 == config.password.path[0]);

    config = ov_vocs_merge_config_from_value(NULL);
    testrun(0 == config.listener.socket.host[0]);

    ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A vocs without merges in its config */
int test_not_configured(void) {

    const char *loops[2] = {"loop1", "loop2"};
    ov_id id = {0};
    uint16_t other = 0x1234;

    testrun(!ov_vocs_merge_cast(NULL));
    testrun(!ov_vocs_merge_cast(&other));
    testrun(!ov_vocs_merge_free(NULL));
    testrun(!ov_vocs_merge_is_connected(NULL));
    ov_vocs_merge_send(NULL);
    ov_vocs_merge_update_loops(NULL);

    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ov_vocs_merge_add(NULL, loops, "alice", "r", id));
    testrun(OV_ERROR_CODE_NOT_FOUND == ov_vocs_merge_remove(NULL, "x", "a"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_remove(NULL, NULL, "a"));

    testrun(shows(NULL, "/enabled", "false"));
    testrun(shows(NULL, "/available", "false"));
    testrun(0 == count(NULL));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_merge(void) {

    FILE *file = fopen(PASSWORD_FILE, "w");
    testrun(file);
    testrun(0 < fprintf(file, "secret\n"));
    testrun(0 == fclose(file));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(io && db);
    testrun(set_group(db, "loop1", "224.0.0.101"));
    testrun(set_group(db, "loop2", "224.0.0.112"));
    testrun(set_group(db, "loop3", "224.0.0.113"));
    testrun(set_group(db, "loop4", "224.0.0.114"));

    size_t changed = 0;
    ov_vocs_merge_config config = {
        .loop = loop,
        .io = io,
        .db = db,
        .listener.socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .password.path = PASSWORD_FILE,
        .callback.userdata = &changed,
        .callback.changed = cb_changed};

    ov_vocs_merge_config wrong = config;
    wrong.password.path[0] = 0;
    testrun(!ov_vocs_merge_create(wrong));
    wrong = config;
    wrong.listener.socket.host[0] = 0;
    testrun(!ov_vocs_merge_create(wrong));
    wrong = config;
    wrong.db = NULL;
    testrun(!ov_vocs_merge_create(wrong));
    // the password would be accepted in the clear
    wrong = config;
    strcpy(wrong.listener.socket.host, "0.0.0.0");
    testrun(!ov_vocs_merge_create(wrong));

    testrun(ov_log_forward_start("test"));
    ov_vocs_merge *self = ov_vocs_merge_create(config);
    testrun(self);
    testrun(!ov_vocs_merge_create(config)); // in use
    testrun(shows(self, "/enabled", "true"));
    testrun(shows(self, "/available", "false"));

    const char *one_two[2] = {"loop1", "loop2"};
    const char *two_three[2] = {"loop2", "loop3"};
    const char *three_four[2] = {"loop3", "loop4"};
    ov_id id = {0};
    ov_id second = {0};

    // nobody to forward anything
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ov_vocs_merge_add(self, one_two, "alice", "role1", id));
    testrun(0 == count(self));

    Service a = {0};
    testrun(service_open(&a, loop, io, config.listener.socket));
    WAIT(1 == a.registered);
    testrun(ov_vocs_merge_is_connected(self));
    testrun(shows(self, "/available", "true"));
    testrun(1 == changed);
    testrun(0 == protocol_told());

    send_event(&a, OV_KEY_MERGES, NULL, NULL);
    WAIT(1 == a.merges);
    testrun(ov_value_is_object(
        ov_value_pointer_get(a.last, "/response/merges")));

    // what is no merge
    const char *same[2] = {"loop1", "loop1"};
    const char *none[2] = {"loop1", NULL};
    const char *unknown[2] = {"loop1", "nowhere"};
    const char *no_group[2] = {"loop1", "loop5"};
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, no_group, "alice", NULL, id));
    // not one the service could join
    testrun(set_group(db, "loop5", "127.0.0.1"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, no_group, "alice", NULL, id));
    testrun(set_group(db, "loop5", "localhost"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, no_group, "alice", NULL, id));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, same, "alice", NULL, id));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, none, "alice", NULL, id));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, unknown, "alice", NULL, id));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_merge_add(self, one_two, NULL, NULL, id));

    // told to the service, once
    testrun(0 == ov_vocs_merge_add(self, one_two, "alice", "role1", id));
    testrun(ov_id_valid(id));
    ov_vocs_merge_send(self);
    ov_vocs_merge_send(self);
    WAIT(2 == a.merges);

    char path[200] = {0};
    snprintf(path, sizeof(path), "/parameter/merges/%s/loops/0/id", id);
    testrun(0 == strcmp("loop1", ov_value_get_string(
                                     ov_value_pointer_get(a.last, path))));
    snprintf(path, sizeof(path),
             "/parameter/merges/%s/loops/1/multicast/host", id);
    testrun(0 == strcmp("224.0.0.112", ov_value_get_string(ov_value_pointer_get(
                                           a.last, path))));

    testrun(1 == count(self));
    testrun(shows(self, "/merges/0/id", id));
    testrun(shows(self, "/merges/0/user", "alice"));
    testrun(shows(self, "/merges/0/role", "role1"));
    testrun(shows(self, "/merges/0/loops/0/id", "loop1"));
    testrun(shows(self, "/merges/0/loops/1/id", "loop2"));
    testrun(shows(self, "/merges/0/active", "false"));
    testrun(1 == changed); // the caller knows

    // a loop is part of one merge only
    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ov_vocs_merge_add(self, two_three, "bob", "role1", second));
    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ov_vocs_merge_add(self, one_two, "bob", "role1", second));
    testrun(0 == second[0]);

    // the state, told once for each change
    send_event(&a, OV_KEY_MERGE, NULL, ov_value_true());
    send_event(&a, OV_KEY_MERGE, id, NULL);
    send_event(&a, OV_KEY_MERGE, "unknown", ov_value_true());
    send_event(&a, OV_KEY_MERGE, id, ov_value_true());
    send_event(&a, OV_KEY_MERGE, id, ov_value_true());
    WAIT(2 == changed);
    testrun(shows(self, "/merges/0/active", "true"));
    send_event(&a, OV_KEY_MERGE, id, ov_value_false());
    WAIT(3 == changed);
    testrun(shows(self, "/merges/0/active", "false"));

    // another service has to wait
    Service b = {0};
    testrun(service_open(&b, loop, io, config.listener.socket));
    b.protocol = "9.0";
    WAIT(1 == b.refused);
    send_event(&b, OV_KEY_MERGE, id, ov_value_true());
    send_event(&b, OV_KEY_MERGES, NULL, NULL);
    WAIT(1 == b.merges);
    testrun(0 != ov_value_api_get_error_code(b.last));
    testrun(3 == changed);

    // a second merge, and the end of the first one, by somebody else
    testrun(0 == ov_vocs_merge_add(self, three_four, "bob", NULL, second));
    testrun(2 == count(self));
    testrun(OV_ERROR_CODE_NOT_FOUND ==
            ov_vocs_merge_remove(self, "unknown", "bob"));
    testrun(0 == ov_vocs_merge_remove(self, id, "bob"));
    testrun(OV_ERROR_CODE_NOT_FOUND == ov_vocs_merge_remove(self, id, NULL));
    testrun(shows(self, "/merges/0/id", second));
    ov_vocs_merge_send(self);
    WAIT(3 == a.merges);
    snprintf(path, sizeof(path), "/parameter/merges/%s", id);
    testrun(!ov_value_pointer_get(a.last, path));
    snprintf(path, sizeof(path), "/parameter/merges/%s", second);
    testrun(ov_value_pointer_get(a.last, path));

    // the service is gone: not active, and all are told to the next one
    send_event(&a, OV_KEY_MERGE, second, ov_value_true());
    WAIT(4 == changed);
    service_close(&a);
    WAIT(5 == changed);
    testrun(shows(self, "/available", "false"));
    testrun(shows(self, "/merges/0/active", "false"));
    ov_app_close(b.app, b.socket);
    WAIT(1 == b.registered);

    // of another version: told, not refused
    testrun(1 == protocol_told());
    ov_log_forward_stop();
    send_event(&b, OV_KEY_MERGES, NULL, NULL);
    WAIT(2 == b.merges);
    snprintf(path, sizeof(path), "/response/merges/%s", second);
    testrun(ov_value_pointer_get(b.last, path));

    // the DB is changed: told again, active again only for the same group
    send_event(&b, OV_KEY_MERGE, second, ov_value_true());
    WAIT(shows(self, "/merges/0/active", "true"));
    changed = 0;
    ov_vocs_merge_update_loops(self);
    testrun(1 == changed);
    testrun(shows(self, "/merges/0/active", "true"));
    ov_vocs_merge_send(self);
    WAIT(3 == b.merges);

    testrun(set_group(db, "loop3", "224.0.0.115"));
    ov_vocs_merge_update_loops(self);
    testrun(shows(self, "/merges/0/active", "false"));

    // a loop which is deleted ends its merge
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop4"));
    ov_vocs_merge_update_loops(self);
    testrun(3 == changed);
    testrun(0 == count(self));
    ov_vocs_merge_update_loops(self);
    testrun(3 == changed);
    ov_vocs_merge_send(self);
    WAIT(4 == b.merges);
    testrun(!ov_value_pointer_get(b.last, path + strlen("/response")));

    // freed with a merge
    testrun(0 == ov_vocs_merge_add(self, one_two, "alice", "role1", id));
    testrun(!ov_vocs_merge_free(self));
    service_close(&b);
    testrun(!ov_io_free(io));
    ov_vocs_db_free(db);
    testrun(!ov_event_loop_free(loop));
    unlink(PASSWORD_FILE);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_merge_config_from_value);
    testrun_test(test_not_configured);
    testrun_test(test_ov_vocs_merge);

    return testrun_counter;
}

testrun_run(all_tests);
