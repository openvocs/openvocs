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
*/
#include "fuzz_app.h"

/*
        @file           fuzz_merge.c

        The manager of the merges (ov_vocs_merge): the messages of any number
        of ov_cc_merge, mixed with merges of the users and changes of the DB,
        see step.
*/

#include "../../../src/lib/ov_vocs/src/ov_vocs_merge.c"

// the DB for tests is not part of the library
#include "../../../src/lib/ov_vocs_db/src/ov_vocs_test_db.c"

static ov_id g_last; // the last merge which was made

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    if (0 == strcmp(event, OV_KEY_REGISTER))
        cb_register(userdata, event, socket, input);
    else if (0 == strcmp(event, OV_KEY_MERGES))
        cb_merges(userdata, event, socket, input);
    else
        cb_merge(userdata, event, socket, input);
}

/* The group of loop<number>: 9 is no group, the others may be the same one */
static void set_group(ov_vocs_db *db, char number, char group) {

    char loop[10] = {0};
    char json[100] = {0};
    snprintf(loop, sizeof(loop), "loop%c", number);
    snprintf(json, sizeof(json), "{\"host\":\"%s.0.0.%i\",\"port\":%i}",
             ('9' == group) ? "10" : "224", (int)(uint8_t)group,
             (int)(uint8_t)group);

    ov_value *value = ov_value_json_decode(json);
    ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, loop, OV_KEY_MULTICAST,
                                 value);
    ov_value_free(value);
}

/* m<loop><loop> merge, u end the last merge, U<id> end any one, s send,
 * g<loop><group> another group, c<socket> closed */
static void step(void *userdata, const char *line) {

    ov_vocs_merge *self = userdata;
    const size_t length = strlen(line);
    char a[10] = {0};
    char b[10] = {0};
    const char *loops[2] = {a, b};

    switch (line[0]) {
    case 'm':
        if (3 > length) return;
        snprintf(a, sizeof(a), "loop%c", line[1]);
        snprintf(b, sizeof(b), "loop%c", line[2]);
        ov_vocs_merge_add(self, loops, "user", (3 < length) ? line + 3 : NULL,
                          g_last);
        break;
    case 'u': ov_vocs_merge_remove(self, g_last, "user"); break;
    case 'U': ov_vocs_merge_remove(self, line + 1, NULL); break;
    case 's': ov_vocs_merge_send(self); break;
    case 'g':
        if (3 > length) return;
        set_group(self->config.db, line[1], line[2]);
        ov_vocs_merge_update_loops(self);
        break;
    case 'c': fuzz_app_close(self->app, line[1] - '0'); break;
    }
}

/* No loop is part of two merges */
static void check(const ov_vocs_merge *self) {

    size_t count = 0;

    for (const Merge *merge = self->merges; merge; merge = merge->next) {

        count++;
        FUZZ_CHECK(0 != strcmp(merge->loop[0].id, merge->loop[1].id));
        FUZZ_CHECK(!merge->active || (-1 != self->socket));

        for (const Merge *other = merge->next; other; other = other->next)
            for (size_t i = 0; i < 4; i++)
                FUZZ_CHECK(0 != strcmp(merge->loop[i / 2].id,
                                       other->loop[i % 2].id));
    }

    FUZZ_CHECK(OV_VOCS_MERGE_MAX >= count);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;
    static ov_vocs_db *db = NULL;

    fuzz_setup();
    if (!loop) {
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
        db = ov_vocs_test_db_create();
        FUZZ_CHECK(loop && db);
    }

    for (char i = '1'; i <= '5'; i++) set_group(db, i, i);
    memset(g_last, 0, sizeof(g_last));

    ov_vocs_merge *self = ov_vocs_merge_create((ov_vocs_merge_config){
        .loop = loop,
        .io = (ov_io *)loop, // not used without connections
        .db = db,
        .listener.socket = {.host = "127.0.0.1", .port = 1, .type = TCP},
        .password.path = "/some/file"});
    FUZZ_CHECK(self);

    fuzz_steps(data, size, self, message, step);
    check(self);

    ov_value *all = ov_vocs_merge_to_value(self);
    FUZZ_CHECK(all);
    ov_value_free(all);

    for (int socket = 0; socket < FUZZ_SOCKETS; socket++)
        fuzz_app_close(self->app, socket);
    check(self);
    FUZZ_CHECK(!ov_vocs_merge_is_connected(self));

    FUZZ_CHECK(!ov_vocs_merge_free(self));
    fuzz_app_clear();
    return 0;
}
