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
        @file           ov_vocs_vad_test.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_base/ov_dict.h>

/* As without memory, if set */
static bool g_dict_set_fails = false;

static bool dict_set(ov_dict *self, void *key, void *value, void **replaced) {

    return g_dict_set_fails ? false : ov_dict_set(self, key, value, replaced);
}

#define ov_dict_set dict_set
#include "ov_vocs_vad.c"
#undef ov_dict_set

#include <ov_test/ov_test.h>

// the DB for tests is not part of the library
#include "../../ov_vocs_db/src/ov_vocs_test_db.c"

#include <stdio.h>
#include <unistd.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

#define PASSWORD_FILE "/tmp/ov_vocs_vad_test_password"

/*----------------------------------------------------------------------------*/

/* Some ov_cc_vad */
typedef struct Vad {

    ov_app *app;
    int socket;

    size_t registered;
    size_t refused;
    size_t loops; // number of "loops" received
    ov_value *last;

} Vad;

static void send_event(Vad *vad, const char *event, const char *parameter) {

    ov_value *msg = ov_value_api_message_create(event, NULL, 0);
    if (parameter)
        ov_value_object_set(msg, OV_VALUE_API_KEY_PARAMETER,
                            ov_value_json_decode(parameter));
    ov_app_send(vad->app, vad->socket, msg);
    ov_value_free(msg);
}

static void vad_connected(void *userdata, int socket) {

    Vad *vad = userdata;
    vad->socket = socket;
    send_event(vad, OV_KEY_REGISTER, NULL);
}

static void vad_closed(void *userdata, int socket) {

    Vad *vad = userdata;
    if (socket == vad->socket) vad->socket = -1;
}

static void vad_event(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(socket);

    Vad *vad = userdata;
    ov_value_free(vad->last);
    vad->last = ov_value_clone(input);

    if (0 == strcmp(name, OV_KEY_LOOPS))
        vad->loops++;
    else if (ov_value_api_get_error_code(input))
        vad->refused++;
    else
        vad->registered++;
}

static bool vad_open(Vad *vad, ov_event_loop *loop, ov_io *io,
                     ov_socket_configuration socket) {

    *vad = (Vad){.socket = -1};
    vad->app = ov_app_create((ov_app_config){
        .loop = loop,
        .io = io,
        .events_in_loop = true,
        .peer.login_path = PASSWORD_FILE,
        .callbacks.userdata = vad,
        .callbacks.connected = vad_connected,
        .callbacks.close = vad_closed});

    if (!vad->app ||
        !ov_app_register(vad->app, OV_KEY_REGISTER, vad, vad_event) ||
        !ov_app_register(vad->app, OV_KEY_LOOPS, vad, vad_event))
        return false;

    ov_app_open_connection(vad->app, (ov_io_socket_config){
                                         .socket = socket,
                                         .auto_reconnect = true});
    return true;
}

static void vad_close(Vad *vad) {

    vad->app = ov_app_free(vad->app);
    vad->last = ov_value_free(vad->last);
}

/*----------------------------------------------------------------------------*/

typedef struct Told {

    size_t count;
    char loop[100];
    bool on;

} Told;

static void cb_active(void *userdata, const char *loop, bool on) {

    Told *told = userdata;
    told->count++;
    told->on = on;
    snprintf(told->loop, sizeof(told->loop), "%s", loop);
}

#define WAIT(condition)                                                        \
    do {                                                                       \
        for (uint64_t start_ = ov_time_get_current_time_usecs();               \
             !(condition) && \
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)         \
            ov_event_loop_run(loop, 10000);                                    \
        testrun(condition);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

int test_ov_vocs_vad_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"socket\":{\"host\":\"127.0.0.1\",\"port\":40001,\"type\":\"TCP\"},"
        "\"password\":{\"path\":\"/some/file\"}}");

    ov_vocs_vad_config config = ov_vocs_vad_config_from_value(val);
    testrun(0 == strcmp("127.0.0.1", config.listener.socket.host));
    testrun(40001 == config.listener.socket.port);
    testrun(0 == strcmp("/some/file", config.password.path));
    testrun(!config.vad.configure);

    ov_value_object_set(
        val, "vad",
        ov_value_json_decode("{\"zero_crossings_rate_hertz\":8000,"
                             "\"powerlevel_density_dbfs\":-50}"));
    config = ov_vocs_vad_config_from_value(val);
    testrun(config.vad.configure);
    testrun(-50 == config.vad.config.powerlevel_density_threshold_db);

    config = ov_vocs_vad_config_from_value(NULL);
    testrun(0 == config.listener.socket.host[0]);

    ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_vad(void) {

    FILE *file = fopen(PASSWORD_FILE, "w");
    testrun(file);
    testrun(0 < fprintf(file, "secret\n"));
    testrun(0 == fclose(file));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(io && db);

    Told told = {0};
    ov_vocs_vad_config config = {
        .loop = loop,
        .io = io,
        .db = db,
        .listener.socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .password.path = PASSWORD_FILE,
        .vad.configure = true,
        .vad.config = {.zero_crossings_rate_threshold_hertz = 7000,
                       .powerlevel_density_threshold_db = -50},
        .callback.userdata = &told,
        .callback.active = cb_active};

    ov_vocs_vad_config wrong = config;
    wrong.password.path[0] = 0;
    testrun(!ov_vocs_vad_create(wrong));
    wrong = config;
    wrong.listener.socket.host[0] = 0;
    testrun(!ov_vocs_vad_create(wrong));
    wrong = config;
    wrong.db = NULL;
    testrun(!ov_vocs_vad_create(wrong));
    testrun(!ov_vocs_vad_free(NULL));
    testrun(!ov_vocs_vad_is_connected(NULL));
    ov_vocs_vad_update_loops(NULL);

    ov_vocs_vad *self = ov_vocs_vad_create(config);
    testrun(self);
    testrun(!ov_vocs_vad_create(config)); // in use

    // nobody to tell them to
    ov_vocs_vad_update_loops(self);

    Vad a = {0};
    testrun(vad_open(&a, loop, io, config.listener.socket));
    WAIT(1 == a.registered);
    testrun(ov_vocs_vad_is_connected(self));
    testrun(-50 == ov_value_get_number(ov_value_pointer_get(
                       a.last, "/response/vad/powerlevel_density_dbfs")));

    // the loops, when it asks and once they are changed
    send_event(&a, OV_KEY_LOOPS, NULL);
    WAIT(1 == a.loops);
    testrun(ov_value_pointer_get(a.last, "/response/loops/loop1/id"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop2"));
    ov_vocs_vad_update_loops(self);
    WAIT(2 == a.loops);
    testrun(ov_value_pointer_get(a.last, "/parameter/loops/loop1/id"));
    testrun(!ov_value_pointer_get(a.last, "/parameter/loops/loop2"));

    // another one has to wait
    Vad b = {0};
    testrun(vad_open(&b, loop, io, config.listener.socket));
    WAIT(1 == b.refused);
    send_event(&b, OV_KEY_VAD, "{\"loop\":\"loop1\",\"on\":true}");
    send_event(&b, OV_KEY_LOOPS, NULL);
    WAIT(1 == b.loops);
    testrun(0 != ov_value_api_get_error_code(b.last));
    testrun(0 == told.count);

    // told once for each change, and for loops which are there
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop1\",\"on\":true}");
    WAIT(1 == told.count);
    testrun(told.on && (0 == strcmp("loop1", told.loop)));
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop1\",\"on\":true}");
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop2\",\"on\":true}");
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop3\",\"on\":false}");
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop3\"}");
    send_event(&a, OV_KEY_VAD, "{\"loop\":1,\"on\":true}");
    send_event(&a, OV_KEY_VAD, NULL);
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop1\",\"on\":false}");
    WAIT(2 == told.count);
    testrun(!told.on && (0 == strcmp("loop1", told.loop)));

    // no memory for the start: not told at all, as its end could not be told
    ov_value *talk = ov_value_api_message_create(OV_KEY_VAD, NULL, 0);
    ov_value *talk_par = ov_value_api_set_parameter(talk);
    testrun(ov_value_object_set(talk_par, OV_KEY_LOOP, ov_value_string("loop1")));
    testrun(ov_value_object_set(talk_par, OV_KEY_ON, ov_value_true()));
    g_dict_set_fails = true;
    cb_vad(self, OV_KEY_VAD, self->socket, talk);
    g_dict_set_fails = false;
    testrun(2 == told.count);
    talk = ov_value_free(talk);

    // a loop which is deleted while somebody talks
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop3\",\"on\":true}");
    WAIT(3 == told.count);
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop3"));
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop3\",\"on\":false}");
    WAIT(4 == told.count);
    testrun(!told.on);

    // gone: what was active is not any more, and the other one is accepted
    send_event(&a, OV_KEY_VAD, "{\"loop\":\"loop1\",\"on\":true}");
    WAIT(5 == told.count);
    vad_close(&a);
    WAIT(6 == told.count);
    testrun(!told.on && (0 == strcmp("loop1", told.loop)));
    testrun(!ov_vocs_vad_is_connected(self));
    ov_app_close(b.app, b.socket);
    WAIT(1 == b.registered);
    testrun(ov_vocs_vad_is_connected(self));

    testrun(!ov_vocs_vad_free(self));
    vad_close(&b);
    testrun(!ov_io_free(io));
    ov_vocs_db_free(db);
    testrun(!ov_event_loop_free(loop));
    unlink(PASSWORD_FILE);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_vad_config_from_value);
    testrun_test(test_ov_vocs_vad);

    return testrun_counter;
}

testrun_run(all_tests);
