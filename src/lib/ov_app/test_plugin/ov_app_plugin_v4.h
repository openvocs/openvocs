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
        @file           ov_app_plugin_v4.h
        @author         Markus Töpfer
        @date           2026-12-22

        ov_app_plugin.h as of 4.6.11, version 4 of the plugins, without its
        comments. For the test that a plugin built with it is loaded still:
        never to be changed.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_plugin_h
#define ov_app_plugin_h

#include "../include/ov_app.h"

#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Version of the interface */
#define OV_APP_PLUGIN_VERSION 4

/** Symbol of the plugin */
#define OV_APP_PLUGIN_SYMBOL openvocs_plugin_app

/** Symbol of its name */
#define OV_APP_PLUGIN_NAME_SYMBOL openvocs_plugin_name

/** Service ov_cc_vocs */
#define OV_APP_PLUGIN_SERVICE_VOCS "ov_cc_vocs"
/** Service ov_cc */
#define OV_APP_PLUGIN_SERVICE_CONTROL "ov_cc"

typedef struct ov_app_plugin_host ov_app_plugin_host;

struct ov_app_plugin_host {

    const char *service;

    ov_event_loop *loop;

    ov_app *app;

    ov_vocs_db *db;

    void (*db_changed)(const ov_app_plugin_host *self);

    bool (*register_event)(const ov_app_plugin_host *self, const char *name,
                           bool before_login, void *userdata,
                           void (*callback)(void *userdata, const char *name,
                                            int socket,
                                            const ov_value *input));

    bool (*subscribe)(const ov_app_plugin_host *self, const char *name,
                      void *userdata,
                      void (*callback)(void *userdata, const char *name,
                                       int socket, const ov_value *input));

    bool (*subscribe_log)(const ov_app_plugin_host *self, void *userdata,
                          void (*callback)(void *userdata,
                                           const ov_value *daemon,
                                           const ov_value *message));

    bool (*subscribe_login)(const ov_app_plugin_host *self, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_app_login *login));

    bool (*is_service_admin)(const ov_app_plugin_host *self, const char *user);

    bool licensed;
};

typedef struct ov_app_plugin {

    uint32_t version;

    void *(*create)(const ov_app_plugin_host *host, const ov_value *config);

    void (*stop)(void *self);

    void (*free)(void *self);

} ov_app_plugin;

/* Export the standard plugin entrypoints when plugins are built with
 * -fvisibility=hidden. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default"))) extern const ov_app_plugin
    OV_APP_PLUGIN_SYMBOL;
__attribute__((visibility("default"))) extern const char
    OV_APP_PLUGIN_NAME_SYMBOL[];
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_app_plugin_h */
