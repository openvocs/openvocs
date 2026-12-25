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
/**
        @file           fuzz_app.c

        The messages of the manager to ov_merge_app, and the merges it makes
        of them. No sockets are opened for the merges.
*/
#include "fuzz_app.h"

#include <ov_net/ov_mc_socket.h>

#define ov_mc_socket(group) (-1)
#define ov_mc_socket_sender(group) (-1)

#include "../../../src/lib/ov_merge/src/ov_merge_core.c"
#include "../../../src/lib/ov_merge/src/ov_merge_app.c"

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    if (0 == strcmp(event, OV_KEY_REGISTER))
        cb_register(userdata, event, socket, input);
    else
        cb_merges(userdata, event, socket, input);
}

/* o<socket> connected, c<socket> closed */
static void step(void *userdata, const char *line) {

    ov_merge_app *self = userdata;

    // (one connection at a time, as with the io)
    if (('o' == line[0]) && fuzz_socket(line[1] - '0') && (0 > self->socket))
        cb_connected(self, line[1] - '0');
    if ('c' == line[0]) fuzz_app_close(self->app, line[1] - '0');
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;

    fuzz_setup();
    if (!loop)
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    // the configuration, and where it comes from
    ov_value *value = ov_value_json_parse((const char *)data, size,
                                          ov_value_config_default(), NULL);
    ov_merge_app_config config = ov_merge_app_config_from_value(value);
    FUZZ_CHECK(memchr(config.login.path, 0, sizeof(config.login.path)));
    ov_value_free(value);

    ov_merge_app *self = ov_merge_app_create(
        (ov_merge_app_config){.loop = loop,
                              .io = (ov_io *)loop, // not used
                              .manager = {.host = "127.0.0.1", .type = TCP},
                              .login.path = "/dev/null"});
    FUZZ_CHECK(self);

    fuzz_steps(data, size, self, message, step);

    FUZZ_CHECK(OV_MERGE_CORE_MAX_MERGES >= ov_merge_core_count(self->core));

    for (const Merge *merge = self->core->merges; merge; merge = merge->next)
        FUZZ_CHECK(merge->id && merge->id[0] && !merge->active &&
                   !same_group(&merge->side[0].group, &merge->side[1].group));

    // without the connection there are no merges
    for (int socket = 0; socket < FUZZ_SOCKETS; socket++)
        fuzz_app_close(self->app, socket);
    FUZZ_CHECK(0 == ov_merge_core_count(self->core));

    FUZZ_CHECK(!ov_merge_app_free(self));
    fuzz_app_clear();
    return 0;
}
