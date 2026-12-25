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
        @file           ov_app_plugins.h
        @author         Markus Töpfer
        @date           2026-12-14

        Load the plugins of a service, see ov_app_plugin.h for the plugins
        themselves.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_plugins_h
#define ov_app_plugins_h

#include "ov_app_plugin.h"

#include <ov_license/ov_license.h>

#include <limits.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Plugins of a service. */
typedef struct ov_app_plugins ov_app_plugins;

/** Part of the config of a service. */
typedef struct ov_app_plugins_config {

    /** Plugins to load, name -> configuration, NULL: none. Left to the caller,
     * used by ov_app_plugins_create only. */
    const ov_value *load;

    /** Directory of the plugins, empty: OV_PLUGINS_INSTALLDIR. The
     * directory and the plugin files must belong to root or the user of
     * the service, and neither the group nor others may write to them:
     * else a plugin is not loaded. */
    char path[PATH_MAX];

    /** Optional license store used to gate plugin loading before dlopen().
     *  When non-NULL, every plugin must be authorized by the active license
     *  for ov_license_feature_for_plugin(name). Left to the caller. */
    ov_license_store *license;

    /** Optional, see ov_app_plugin_host.is_service_admin: called with the
     *  userdata of ov_app_plugins_create. Left to the caller. */
    bool (*is_service_admin)(void *userdata, const char *user);

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_app_plugins_config;

/**
    Read the config from "plugins" of input:

        {
            "plugins" : {
                "path" : "/usr/lib/openvocs/plugins",
                "load" : { "<name>" : { ... } }
            }
        }

    load is part of input, which has to be there until the plugins are created.

    NOTE Whoever chooses the path runs any code: it is not to be taken from
    somebody else, e.g. a configuration received.
*/
ov_app_plugins_config ov_app_plugins_config_from_value(const ov_value *input);

/**
    Load the plugins, and add their events to the app. The events which are part
    of the app are protected, see ov_app_protect_events. To be called by the
    thread of the event loop, before clients are able to connect.

    NOTE Plugins are loaded before the app processes any event: the
    subscriptions are walked without lock by the workers, and a plugin which
    fails is rolled back (its subscriptions removed). Once the app processed
    an event, NULL is returned and nothing is loaded.

    @param config       plugins to load
    @param service      one of OV_APP_PLUGIN_SERVICE_*
    @param app          app of the service
    @param db           DB of the service, or NULL
    @param loop         event loop of the service
    @param userdata     given to db_changed
    @param db_changed   optional, see ov_app_plugin_host.db_changed
    @returns NULL if the app is not to be used. Plugins which fail are left out.
*/
ov_app_plugins *ov_app_plugins_create(ov_app_plugins_config config,
                                        const char *service, ov_app *app,
                                        ov_vocs_db *db, ov_event_loop *loop,
                                        void *userdata,
                                        void (*db_changed)(void *userdata));

/**
    Tell the plugins of log messages received from a daemon, see subscribe_log of
    ov_app_plugin_host. By any thread, until ov_app_plugins_stop (calls after
    stop are ignored; ov_app_plugins_stop waits for in-flight calls to finish).

    @param self     the plugins, or NULL
    @param daemon   object with type and name of the daemon
    @param messages array of messages, the ones which are not valid are left out
*/
void ov_app_plugins_tell_log(const ov_app_plugins *self, const ov_value *daemon,
                             const ov_value *messages);

/** To be called before the app is freed, may be called again. Stops log
 * delivery (waiting for in-flight ov_app_plugins_tell_log calls, which new
 * calls do not delay) and invokes each plugin's stop hook. Not to be called
 * from a log callback of a plugin. */
void ov_app_plugins_stop(ov_app_plugins *self);

/** To be called once the app was freed: its threads use the plugins.
 * @returns NULL */
ov_app_plugins *ov_app_plugins_free(ov_app_plugins *self);

/** Number of the plugins loaded. */
size_t ov_app_plugins_count(const ov_app_plugins *self);

/** Whether the plugin with this name (the one of "load") was loaded. One which
 * is configured, but was left out (e.g. no license, or it failed), is not. By
 * any thread, until ov_app_plugins_free. */
bool ov_app_plugins_is_loaded(const ov_app_plugins *self, const char *name);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_app_plugins_h */
