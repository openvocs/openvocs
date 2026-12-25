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
        @file           ov_app_test_plugin.c
        @author         Markus Töpfer
        @date           2026-12-14

        Plugin loaded by the tests of ov_app, ov_vocs and ov_core, an example
        as well.

        Config: { "event" : "<name>", "public" : "<name>",
                  "subscribe" : "<name>", "log" : false, "fail" : false }

        The event is answered with the user and its roles of the DB, the public
        one (optional) with an empty response, after db_changed. The event
        subscribed to (optional) is counted, unless it has a password, and so
        are the messages of the daemon "one" with "log". With
        "fail" nothing is created after the events were added.

        ------------------------------------------------------------------------
*/
#include "../include/ov_app_plugin.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_utils.h>
#include <ov_value/ov_value_api.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// looked up by the test
OV_EXPORT extern int ov_app_test_plugin_calls[3];
int ov_app_test_plugin_calls[3] = {0}; // create, stop, free

OV_EXPORT extern atomic_int ov_app_test_plugin_told;
atomic_int ov_app_test_plugin_told = 0;

OV_EXPORT extern atomic_int ov_app_test_plugin_logs;
atomic_int ov_app_test_plugin_logs = 0;

OV_EXPORT extern atomic_int ov_app_test_plugin_logins;
atomic_int ov_app_test_plugin_logins = 0;

typedef struct {

    const ov_app_plugin_host *host;

} Plugin;

/*----------------------------------------------------------------------------*/

static void cb_event(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    const ov_app_plugin_host *host = ((Plugin *)userdata)->host;

    ov_value *msg = ov_value_api_create_success_response(input);
    ov_value *out = ov_value_api_get_response(msg);
    char *user = ov_app_get_user(host->app, socket);

    ov_value *roles = ov_vocs_db_get_user_roles(host->db, user);
    ov_value *id = ov_value_string(user);

    if (!ov_value_object_set(out, "roles", roles)) ov_value_free(roles);
    if (!ov_value_object_set(out, "user", id)) ov_value_free(id);

    ov_app_send(host->app, socket, msg);
    ov_value_free(msg);
    free(user);
}

/*----------------------------------------------------------------------------*/

static void cb_public(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(name);

    ov_value *msg = ov_value_api_create_success_response(input);
    const ov_app_plugin_host *host = ((Plugin *)userdata)->host;
    host->db_changed(host);
    ov_app_send(host->app, socket, msg);
    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static void cb_subscribed(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(userdata);
    UNUSED(name);
    UNUSED(socket);

    if (!ov_value_pointer_get(input, "/parameter/password"))
        ov_app_test_plugin_told++;
}

/*----------------------------------------------------------------------------*/

static void cb_log(void *userdata, const ov_value *daemon,
                   const ov_value *message) {

    UNUSED(userdata);

    const char *name = ov_value_get_string(ov_value_object_get(daemon, "name"));

    if (name && (0 == strcmp("one", name)) &&
        ov_value_object_get(message, "message"))
        ov_app_test_plugin_logs++;
}

/*----------------------------------------------------------------------------*/

static void cb_login(void *userdata, const ov_app_login *login) {

    UNUSED(userdata);

    if ((0 == strcmp("alice", login->user)) &&
        (OV_APP_LOGIN_REJECTED == login->result))
        ov_app_test_plugin_logins++;
}

/*----------------------------------------------------------------------------*/

static void *plugin_create(const ov_app_plugin_host *host,
                           const ov_value *config) {

    ov_app_test_plugin_calls[0]++;

    const char *event =
        ov_value_get_string(ov_value_object_get(config, "event"));
    const char *public =
        ov_value_get_string(ov_value_object_get(config, "public"));

    const char *subscribe =
        ov_value_get_string(ov_value_object_get(config, "subscribe"));

    Plugin *self = calloc(1, sizeof(Plugin));
    if (!self) return NULL;

    self->host = host;

    if (host->register_event(host, event, false, self, cb_event) &&
        (!public ||
         host->register_event(host, public, true, self, cb_public)) &&
        (!subscribe || host->subscribe(host, subscribe, self, cb_subscribed)) &&
        (!ov_value_is_true(ov_value_object_get(config, "log")) ||
         (host->subscribe_log(host, self, cb_log) &&
          host->subscribe_login(host, self, cb_login) &&
          !host->subscribe_login(host, self, cb_login))) &&
        !ov_value_is_true(ov_value_object_get(config, "fail")))
        return self;

    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void plugin_stop(void *self) {

    UNUSED(self);
    ov_app_test_plugin_calls[1]++;
}

/*----------------------------------------------------------------------------*/

static void plugin_free(void *self) {

    ov_app_test_plugin_calls[2]++;
    free(self);
}

/*----------------------------------------------------------------------------*/

extern const char OV_APP_PLUGIN_NAME_SYMBOL[];
#ifndef TEST_PLUGIN_NAME
#define TEST_PLUGIN_NAME "ov_app_test_plugin"
#endif

const char OV_APP_PLUGIN_NAME_SYMBOL[] = TEST_PLUGIN_NAME;

extern const ov_app_plugin OV_APP_PLUGIN_SYMBOL;

const ov_app_plugin OV_APP_PLUGIN_SYMBOL = {.version = OV_APP_PLUGIN_VERSION,
                                              .create = plugin_create,
                                              .stop = plugin_stop,
                                              .free = plugin_free};
