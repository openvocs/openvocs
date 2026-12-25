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
        @file           ov_app_plugin.h
        @author         Markus Töpfer
        @date           2026-12-14

        Plugins of ov_cc_vocs (ov_vocs_api) and of ov_cc (ov_core): shared
        objects with events of their own for the clients. A plugin gets the app
        and the DB of the service. It adds new events, and may subscribe to the
        ones which are there, but it cannot replace them.

        Plugins are loaded before the app processes events, never later (see
        ov_app_plugins_create): the workers walk the subscriptions without
        lock, so none may be removed once events flow.

        A plugin is written like this:

            #include <ov_app/ov_app_plugin.h>

            typedef struct { ov_app *app; ov_vocs_db *db; } Hello;

            static void cb_hello(void *userdata, const char *name, int socket,
                                 const ov_value *input) {

                Hello *self = userdata;

                ov_value *out = ov_value_api_create_success_response(input);
                ov_app_send(self->app, socket, out);
                ov_value_free(out);
            }

            static void *hello_create(const ov_app_plugin_host *host,
                                      const ov_value *config) {

                Hello *self = calloc(1, sizeof(Hello));
                if (!self) return NULL;

                self->app = host->app;
                self->db = host->db;

                if (host->register_event(host, "hello", false, self, cb_hello))
                    return self;

                free(self);
                return NULL;
            }

            static void hello_free(void *self) { free(self); }

            const ov_app_plugin OV_APP_PLUGIN_SYMBOL = {
                .version = OV_APP_PLUGIN_VERSION,
                .create = hello_create,
                .free = hello_free};

        It is built as `<name>.so` and installed at OV_PLUGINS_INSTALLDIR
        (/usr/lib/openvocs/plugins). It is loaded if the configuration of the
        service names it, see ov_app_plugins.h:

            "plugins" : { "load" : { "<name>" : { whatever it reads } } }

            ov_cc_vocs  within the configuration ov_cc has for the vocs
            ov_cc       within "control" of its config file

        A plugin which cannot be loaded, or is not created, is logged and left
        out. The service works without it.

        NOTE A plugin is part of the process, not a sandbox: it may do whatever
        the service may do, and takes it down if it crashes.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_plugin_h
#define ov_app_plugin_h

#include "ov_app.h"

#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Version of the structs below. Members are appended only, with a new version:
 * the ones of ov_app_plugin from its reserved ones or after them, the ones of
 * ov_app_plugin_host always after its reserved ones, so that its size tells
 * whether they are there. A service loads the plugins of the
 * versions OV_APP_PLUGIN_VERSION_MIN to its own: a plugin is not to be built
 * again for a newer service of the same major version, if it links no library
 * of openvocs (their names have the minor release: libov_*.so.4.8). A plugin of
 * a later version than the one of the service is not loaded.
 *
 * 4: ov_app_plugin_host.is_service_admin and licensed
 * 5: ov_app_plugin_host.size, room for later members */
#define OV_APP_PLUGIN_VERSION 5

/** The oldest version of a plugin which is loaded. */
#define OV_APP_PLUGIN_VERSION_MIN 4

/** Whether the host has a member, which was appended after version 5: to be
 * checked by a plugin before it is used, if the plugin is to be loaded by
 * services without it as well (its version is the one of these then). */
#define OV_APP_PLUGIN_HOST_HAS(host, member)                                   \
    ((host)->size >= offsetof(ov_app_plugin_host, member) +                    \
                         sizeof((host)->member))

/** Name of the ov_app_plugin each plugin exports. */
#define OV_APP_PLUGIN_SYMBOL openvocs_plugin_app

/** Name of the array of char with the name of the plugin, without ".so":
 *
 *      extern const char OV_APP_PLUGIN_NAME_SYMBOL[];
 *      const char OV_APP_PLUGIN_NAME_SYMBOL[] = "my_plugin";
 *
 * Required if plugins need a license (see ov_license.h): the name of the file
 * could be the one of some other plugin. Not used otherwise. */
#define OV_APP_PLUGIN_NAME_SYMBOL openvocs_plugin_name

/*----------------------------------------------------------------------------*/

/** Service ov_cc_vocs, see ov_app_plugin_host.service */
#define OV_APP_PLUGIN_SERVICE_VOCS "ov_cc_vocs"
/** Service ov_cc, see ov_app_plugin_host.service */
#define OV_APP_PLUGIN_SERVICE_CONTROL "ov_cc"

/*----------------------------------------------------------------------------*/

/** What a plugin gets of the service. Valid until free of the plugin was
 * called, but app until stop only. */
typedef struct ov_app_plugin_host ov_app_plugin_host;

struct ov_app_plugin_host {

    /** Service the plugin is loaded by, one of OV_APP_PLUGIN_SERVICE_*. */
    const char *service;

    /** Event loop of the service, e.g. for timers. */
    ov_event_loop *loop;

    /** App of the service: the connections of the voice clients, or of the web
     * clients of ov_cc (not the ones of the services connected there). See
     * ov_app.h. Not to be freed.
     *
     * NOTE The data of a socket (ov_app_set_socket_data) is the one of the
     * service, with what the client listens to: replaced by a plugin, the
     * client is not told of its loops any more. Keep data by socket yourself. */
    ov_app *app;

    /** Users, roles and loops, see ov_vocs_db.h. Not to be freed, it is saved
     * by the service. NULL if the service has none.
     *
     * NOTE Users, roles, loops and layouts are the ones of ov_cc: what is
     * changed within ov_cc_vocs is replaced by its next update, unless it was
     * told by db_changed. */
    ov_vocs_db *db;

    /** To be called at once after a plugin changed users, roles, loops or
     * layouts. By any thread, until free, not with the DB locked. It returns at
     * once, the event loop does the rest:
     *
     * ov_cc        the DB is saved, and sent to each vocs.
     *
     * ov_cc_vocs   the changes are sent to ov_cc, which saves them and sends
     *              its DB to each vocs, this one as well. Without connection to
     *              ov_cc they are sent once it is there again, unless the vocs
     *              was stopped meanwhile. If ov_cc refuses them they are
     *              undone, e.g. an id in use. Without TLS the user the vocs
     *              logs in with at ov_cc needs to be the admin of the domain or
     *              project too, see ov_vocs_db_api_apply_changes. */
    void (*db_changed)(const ov_app_plugin_host *self);

    /**
        Add an event to the app. To be called within create only.

        The event is accepted once create was successful. An event which is
        there already (of the service, or of another plugin) is refused, as it
        is by ov_app_register: to be told of it, see subscribe.

        The callback is called by the worker threads of the app, by several at
        once for different sockets. It has to answer the event itself, see
        ov_app_send, and to check whether the user (ov_app_get_user) may do
        what it asks for, see ov_vocs_db_authorize.

        @param self         host given to create
        @param name         name of the event
        @param before_login true: clients not logged in may send the event too
        @param userdata     given to the callback, not NULL
        @param callback     called for each event
        @returns false if the event was not added
    */
    bool (*register_event)(const ov_app_plugin_host *self, const char *name,
                           bool before_login, void *userdata,
                           void (*callback)(void *userdata, const char *name,
                                            int socket,
                                            const ov_value *input));

    /**
        Subscribe to an event of the service, or of a plugin loaded before. To
        be called within create only, calls begin once create was successful.

        The callback is called after the event was processed, by a worker
        thread as well. It gets a copy without secrets, and must not answer.
        What is told is the request of the client, not whether it was
        successful, see ov_app_subscribe. For logins see subscribe_login.

        @param self     host given to create
        @param name     name of the event, e.g. "client_switch_loop_state"
        @param userdata given to the callback, not NULL
        @param callback called for each event
        @returns false if there is no such event
    */
    bool (*subscribe)(const ov_app_plugin_host *self, const char *name,
                      void *userdata,
                      void (*callback)(void *userdata, const char *name,
                                       int socket, const ov_value *input));

    /**
        Get the log messages the daemons send to ov_cc (event "log", see
        ov_core.h). To be called within create only, and once by each plugin.
        Calls begin once create was successful.

        The callback is called for each message of a daemon which is registered,
        after the message was written to the log of ov_cc. It is called by the
        worker threads of the daemons, by several at once, and the daemon waits
        for its answer meanwhile. A daemon which got no answer sends its messages
        again: they have the same uuid. The messages of ov_cc itself are not
        told.

        @param self     host given to create
        @param userdata given to the callback, not NULL
        @param callback daemon is what the daemon is registered as ("type" and
                        "name"), message is checked, see ov_log_value.h. host,
                        pid and application of it are what the daemon claims.
                        Both are valid within the callback only
        @returns false if the service gets no log messages
                 (OV_APP_PLUGIN_SERVICE_VOCS)
    */
    bool (*subscribe_log)(const ov_app_plugin_host *self, void *userdata,
                          void (*callback)(void *userdata,
                                           const ov_value *daemon,
                                           const ov_value *message));

    /**
        Get the outcome of the logins of the clients, see
        ov_app_subscribe_login. To be called within create only, and once by
        each plugin. Calls begin once create was successful, by the event loop.

        @param self     host given to create
        @param userdata given to the callback, not NULL
        @param callback called for each login, must not block
        @returns false if it is too late, or not the first call
    */
    bool (*subscribe_login)(const ov_app_plugin_host *self, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_app_login *login));

    /**
        Whether user is an admin of the service itself (ov_cc: one of
        control/admins, without them nobody), who sees what is of all domains.
        The admin of a domain is none: to check what is of one domain only see
        ov_vocs_db_authorize. By any thread.

        NULL for a service without such admins (ov_cc_vocs): check it
        before the call.
    */
    bool (*is_service_admin)(const ov_app_plugin_host *self, const char *user);

    /** Whether the plugin was loaded as the license of the service allows it
     *  (a license store checks each plugin, see ov_license.h). False without
     *  one: a plugin which needs a license refuses to be created then, it is
     *  not loaded by a configuration without "license". */
    bool licensed;

    /** Size of this struct as the service has it, see OV_APP_PLUGIN_HOST_HAS.
     * (Since version 5) */
    size_t size;

    /** NULL, never given another meaning: members of later versions are
     * appended after them, see OV_APP_PLUGIN_HOST_HAS. */
    void (*reserved[8])(void);
};

/*----------------------------------------------------------------------------*/

/** What a plugin exports as OV_APP_PLUGIN_SYMBOL. All functions are called by
 * the thread of the event loop. */
typedef struct ov_app_plugin {

    /** OV_APP_PLUGIN_VERSION, has to stay the first member. */
    uint32_t version;

    /**
        Create the plugin, before clients are able to connect.

        @param host     kept by the caller until free was called
        @param config   object of the plugin within "plugins", valid within
                        this function only
        @returns data of the plugin, NULL on error (nothing else is called then,
        none of its events is added, and it is subscribed to nothing)
    */
    void *(*create)(const ov_app_plugin_host *host, const ov_value *config);

    /** Optional. The app is about to be freed: whatever else of the plugin
     * uses it (threads, timers) has to be stopped when this returns. Callbacks
     * of events may still run. */
    void (*stop)(void *self);

    /** Free the data of the plugin. The app is gone, and none of the callbacks
     * runs any more. */
    void (*free)(void *self);

    /** For later versions, MUST be NULL. (Since version 5: a plugin of version 4
     * ends before, the service reads them only of the later ones) */
    void (*reserved[4])(void);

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
