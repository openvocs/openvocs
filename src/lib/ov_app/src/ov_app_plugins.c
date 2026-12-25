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
        @file           ov_app_plugins.c
        @author         Markus Töpfer
        @date           2026-12-14

        The events of a plugin are kept until it was created, and added to the
        app then: one which fails leaves nothing behind.

        ------------------------------------------------------------------------
*/
#include "../include/ov_app_plugins.h"
#include "ov_app_internal.h"

#include <ov_base/ov_string.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_log_value.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NAME_MAX_LENGTH 64

#define STRING(x) #x
#define STRING_OF(x) STRING(x)

/*----------------------------------------------------------------------------*/

typedef struct Event {

    char *name;
    bool subscribe; // to the event of somebody else
    bool before_login;
    void *userdata;
    void (*callback)(void *userdata, const char *name, int socket,
                     const ov_value *input);

    struct Event *next;

} Event;

typedef struct Plugin {

    ov_app_plugin_host host; // first one, see register_event

    char name[NAME_MAX_LENGTH + 1];
    void *handle;
    int fd; // of the file loaded, open while the handle is, or -1
    const ov_app_plugin *module;
    void *data; // NULL until created
    bool stopped;

    Event *events; // not part of the app yet

    // not changed after create, so used without lock
    struct {
        void *userdata;
        void (*callback)(void *userdata, const ov_value *daemon,
                         const ov_value *message);
    } log;

    // not part of the app yet
    struct {
        void *userdata;
        void (*callback)(void *userdata, const ov_app_login *login);
    } login;

    const struct ov_app_plugins *plugins; // it is part of
    struct Plugin *next;

} Plugin;

struct ov_app_plugins {

    ov_app_plugin_host host; // what each plugin gets
    char path[PATH_MAX];

    void *userdata;
    void (*db_changed)(void *userdata);
    bool (*is_service_admin)(void *userdata, const char *user);

    ov_license_store *license; // optional, non-owning

    /* tell_log counts itself in, then checks stopped. stop sets stopped,
     * then waits for the count to drop to 0: calls coming later see stopped
     * and do not count themselves in for long, so stop is never kept waiting
     * by a stream of log messages. Sequentially consistent: either stop sees
     * the call counted, or the call sees stopped. */
    atomic_bool stopped;
    atomic_size_t log_calls; // in ov_app_plugins_tell_log

    Plugin *first;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS
 *
 *      ------------------------------------------------------------------------
 */

static void events_free(Plugin *self) {

    while (self->events) {

        Event *event = self->events;
        self->events = event->next;
        free(event->name);
        free(event);
    }
}

/*----------------------------------------------------------------------------*/

static bool keep_event(Plugin *self, Event event) {

    Event *copy = calloc(1, sizeof(Event));
    char *name = ov_string_dup(event.name);

    if (!copy || !name) {
        free(copy);
        free(name);
        return false;
    }

    *copy = event;
    copy->name = name;
    copy->next = self->events;
    self->events = copy;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The plugin, if it is within its create */
static Plugin *plugin_in_create(const ov_app_plugin_host *host,
                                const char *name) {

    Plugin *self = (Plugin *)host;
    if (!self->data) return self;

    ov_log_error("plugin %s: event %s refused, it is too late", self->name,
                 name);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool register_event(const ov_app_plugin_host *host, const char *name,
                           bool before_login, void *userdata,
                           void (*callback)(void *userdata, const char *name,
                                            int socket,
                                            const ov_value *input)) {

    if (!host || !name || !name[0] || !userdata || !callback) return false;

    Plugin *self = plugin_in_create(host, name);
    if (!self) return false;

    bool used = ov_app_is_registered(self->host.app, name);

    for (Event *event = self->events; event && !used; event = event->next)
        used = !event->subscribe && (0 == strcmp(event->name, name));

    if (used) {
        ov_log_error("plugin %s: there is an event %s already", self->name,
                     name);
        return false;
    }

    return keep_event(self, (Event){.name = (char *)name,
                                    .before_login = before_login,
                                    .userdata = userdata,
                                    .callback = callback});
}

/*----------------------------------------------------------------------------*/

static bool subscribe(const ov_app_plugin_host *host, const char *name,
                      void *userdata,
                      void (*callback)(void *userdata, const char *name,
                                       int socket, const ov_value *input)) {

    if (!host || !name || !userdata || !callback) return false;

    Plugin *self = plugin_in_create(host, name);
    if (!self) return false;

    if (!ov_app_is_registered(self->host.app, name)) {
        ov_log_error("plugin %s: no event %s to subscribe to", self->name,
                     name);
        return false;
    }

    return keep_event(self, (Event){.name = (char *)name,
                                    .subscribe = true,
                                    .userdata = userdata,
                                    .callback = callback});
}

/*----------------------------------------------------------------------------*/

static bool subscribe_log(const ov_app_plugin_host *host, void *userdata,
                          void (*callback)(void *userdata,
                                           const ov_value *daemon,
                                           const ov_value *message)) {

    if (!host || !userdata || !callback) return false;

    Plugin *self = plugin_in_create(host, "log");
    if (!self || self->log.callback) return false;

    if (0 != strcmp(OV_APP_PLUGIN_SERVICE_CONTROL, self->host.service)) {
        ov_log_error("plugin %s: %s gets no log messages", self->name,
                     self->host.service);
        return false;
    }

    self->log.userdata = userdata;
    self->log.callback = callback;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool subscribe_login(const ov_app_plugin_host *host, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_app_login *login)) {

    if (!host || !userdata || !callback) return false;

    Plugin *self = plugin_in_create(host, "login");
    if (!self || self->login.callback) return false;

    self->login.userdata = userdata;
    self->login.callback = callback;
    return true;
}

/*----------------------------------------------------------------------------*/

void ov_app_plugins_tell_log(const ov_app_plugins *self, const ov_value *daemon,
                             const ov_value *messages) {

    if (!self) return;

    ov_app_plugins *mutable_self = (ov_app_plugins *)self;
    if (atomic_load_explicit(&mutable_self->stopped, memory_order_acquire))
        return;

    const Plugin *first = self->first;
    while (first && !first->log.callback) first = first->next;
    if (!first) return;

    atomic_fetch_add(&mutable_self->log_calls, 1);

    if (!atomic_load(&mutable_self->stopped)) {

        const size_t count = ov_value_array_count(messages);

        for (size_t i = 0; i < count; i++) {

            ov_value *message =
                ov_log_value_check(ov_value_array_get(messages, i));
            if (!message) continue;

            for (const Plugin *p = first; p; p = p->next)
                if (p->log.callback)
                    p->log.callback(p->log.userdata, daemon, message);

            ov_value_free(message);
        }
    }

    atomic_fetch_sub(&mutable_self->log_calls, 1);
}

/*----------------------------------------------------------------------------*/

static void rollback_events(Plugin *self, const Event *stop_at) {

    for (const Event *ev = self->events; ev && (ev != stop_at); ev = ev->next) {
        if (ev->subscribe) {
            ov_app_i_unsubscribe(self->host.app, ev->name, ev->userdata,
                                 ev->callback);
        } else {
            ov_app_i_unregister(self->host.app, ev->name);
        }
    }
}

static bool add_events(Plugin *self) {

    for (const Event *event = self->events; event; event = event->next) {

        bool (*add)(ov_app *, const char *, void *,
                    void (*)(void *, const char *, int, const ov_value *)) =
            event->subscribe      ? ov_app_subscribe
            : event->before_login ? ov_app_register_public
                                  : ov_app_register;

        if (!add(self->host.app, event->name, event->userdata,
                 event->callback)) {
            rollback_events(self, event);
            return false;
        }
    }

    if (self->login.callback &&
        !ov_app_subscribe_login(self->host.app, self->login.userdata,
                                self->login.callback)) {
        rollback_events(self, NULL);
        return false;
    }

    events_free(self);
    return true;
}

/*----------------------------------------------------------------------------*/

static void db_changed(const ov_app_plugin_host *host) {

    if (!host) return;

    const ov_app_plugins *plugins = ((const Plugin *)host)->plugins;
    if (plugins->db_changed) plugins->db_changed(plugins->userdata);
}

/*----------------------------------------------------------------------------*/

static bool is_service_admin(const ov_app_plugin_host *host, const char *user) {

    if (!host || !user) return false;

    const ov_app_plugins *plugins = ((const Plugin *)host)->plugins;

    return plugins->is_service_admin &&
           plugins->is_service_admin(plugins->userdata, user);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOAD
 *
 *      ------------------------------------------------------------------------
 */

static Plugin *plugin_free(Plugin *self) {

    if (self->data) self->module->free(self->data);

    events_free(self);
    if (self->handle) dlclose(self->handle);
    if (-1 < self->fd) close(self->fd);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The name is part of a path */
static bool is_name(const char *name) {

    size_t length = strspn(name, "abcdefghijklmnopqrstuvwxyz"
                                 "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                 "0123456789_-");

    return (0 < length) && (length <= NAME_MAX_LENGTH) && !name[length];
}

/*----------------------------------------------------------------------------*/

/* Who may write to it may change the code of the service: root or the user
 * of the service, nobody else (no group, no others) */
static bool owned_safely(const struct stat *st) {

    return (0 == (st->st_mode & (S_IWGRP | S_IWOTH))) &&
           ((0 == st->st_uid) || (geteuid() == st->st_uid));
}

/*----------------------------------------------------------------------------*/

static bool directory_is_safe(const char *name, const char *directory) {

    struct stat st = {0};

    if ((0 != stat(directory, &st)) || !S_ISDIR(st.st_mode) ||
        !owned_safely(&st)) {
        ov_log_error("plugin %s not loaded: %s is no directory of root or "
                     "this user, or others may write to it",
                     name, directory);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Who may write to a directory above the plugin may rename it, and put
 * another one in its place: each directory of resolved (a path without
 * links, of realpath) up to / is one of root or the user of the service,
 * which nobody else may write to. Checked without following links: there
 * are none in resolved, one which is there now was put in place meanwhile. */
static bool parents_are_safe(const char *name, const char *resolved) {

    char path[PATH_MAX] = {0};
    size_t length = strlen(resolved);

    if (('/' != resolved[0]) || (length >= sizeof(path))) return false;
    memcpy(path, resolved, length + 1);

    char *slash = strrchr(path, '/');

    while (slash) {

        // the directory of this part, "/" for the root
        if (slash == path) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }

        struct stat st = {0};
        if ((0 != lstat(path, &st)) || !S_ISDIR(st.st_mode) ||
            !owned_safely(&st)) {
            ov_log_error("plugin %s not loaded: %s is no directory of root or "
                         "this user, or others may write to it",
                         name, path);
            return false;
        }

        if (0 == strcmp(path, "/")) break;
        slash = strrchr(path, '/');
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Loads the file checked at *fd_io: Linux by the descriptor, so the file
 * cannot be swapped between the check and the load. The loader knows an
 * object by its name, /proc/self/fd/<fd>: *fd_io stays open while the handle
 * lives, so no other plugin gets this name. If a descriptor number is still
 * taken by an object which was not unloaded, a fresh unused descriptor copy
 * is obtained via F_DUPFD_CLOEXEC.
 *
 * On systems without /proc/self/fd (macOS), or with each name of 64 taken,
 * the canonical path checked by parents_are_safe() is loaded. Device and
 * inode of the path (lstat) are compared to the ones of the file checked
 * (st, of fstat) before dlopen - no constructor of another file is run if
 * it was swapped before - and after it. This is detection, no prevention:
 * the window between the check before and dlopen remains (in a directory
 * only root or this user may write to, see directory_is_safe). */
/* The file at path (not following a link) is the one of st */
static bool same_file_at(const char *path, const struct stat *st,
                         struct stat *now) {

    return (0 == lstat(path, now)) && S_ISREG(now->st_mode) &&
           (now->st_dev == st->st_dev) && (now->st_ino == st->st_ino);
}

static void *load_checked(const char *path, int *fd_io,
                          const struct stat *st) {

#if defined(__linux__)

    int fd = *fd_io;

    if (0 == access("/proc/self/fd", F_OK)) {

        char fd_path[64] = {0};
        int candidate = fd;

        for (int tries = 0; tries < 64; tries++) {

            int use_fd = (0 == tries)
                             ? fd
                             : fcntl(fd, F_DUPFD_CLOEXEC, candidate);
            if (use_fd < 0)
                break;

            snprintf(fd_path, sizeof(fd_path), "/proc/self/fd/%i", use_fd);

            void *loaded =
                dlopen(fd_path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
            dlerror();

            if (!loaded) {
                void *handle = dlopen(fd_path, RTLD_NOW | RTLD_LOCAL);
                if (handle && (use_fd != fd)) {
                    close(fd);
                    *fd_io = use_fd;
                } else if (!handle && (use_fd != fd)) {
                    close(use_fd);
                }
                return handle;
            }

            dlclose(loaded);
            candidate = use_fd + 1;
            if (use_fd != fd)
                close(use_fd);
        }

        // each name taken: by the path, checked below as elsewhere
    }

#else
    (void)fd_io;
#endif

    struct stat now = {0};

    if (!same_file_at(path, st, &now)) {
        ov_log_error("plugin %s changed after it was checked", path);
        return NULL;
    }

    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) return NULL;

    if (!same_file_at(path, st, &now)) {
        dlclose(handle);
        ov_log_error("plugin %s changed while it was loaded", path);
        return NULL;
    }

    return handle;
}

/*----------------------------------------------------------------------------*/

/* An older plugin reads the first members of the host, and has the first ones of
 * ov_app_plugin only: whatever was appended is not to be read of it */
static bool is_known_version(uint32_t version) {

    return (OV_APP_PLUGIN_VERSION_MIN <= version) &&
           (OV_APP_PLUGIN_VERSION >= version);
}

/*----------------------------------------------------------------------------*/

static bool open_module(Plugin *self, const char *directory) {

    if (!directory[0]) directory = OV_PLUGINS_INSTALLDIR;

    char path[PATH_MAX] = {0};
    int length =
        snprintf(path, sizeof(path), "%s/%s.so", directory, self->name);

    if ((0 > length) || (sizeof(path) <= (size_t)length)) {
        ov_log_error("plugin %s: path is too long", self->name);
        return false;
    }

    if (!directory_is_safe(self->name, directory)) return false;

    /* The file of the plugin, wherever links of the path lead, is loaded by
     * the path checked: the one without links */
    char resolved[PATH_MAX] = {0};
    if (!realpath(path, resolved)) {
        ov_log_error("plugin %s not loaded: cannot open %s", self->name, path);
        return false;
    }

    if (!parents_are_safe(self->name, resolved)) return false;
    memcpy(path, resolved, sizeof(path));

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        ov_log_error("plugin %s not loaded: cannot open %s", self->name, path);
        return false;
    }
    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) || !owned_safely(&st)) {
        ov_log_error("plugin %s not loaded: %s is no regular file of root or "
                     "this user, or others may write to it",
                     self->name, path);
        close(fd);
        return false;
    }

    dlerror();
    self->handle = load_checked(path, &fd, &st);

    if (!self->handle) {
        const char *reason = dlerror();
        close(fd);
        ov_log_error("plugin %s not loaded: %s", self->name,
                     reason ? reason : path);
        return false;
    }

    // the name of the handle on Linux: closed with it
    self->fd = fd;

    self->module = dlsym(self->handle, STRING_OF(OV_APP_PLUGIN_SYMBOL));
    if (!self->module) {
        ov_log_error("%s is no plugin of openvocs", path);
        return false;
    }

    if (!is_known_version(self->module->version)) {
        ov_log_error("plugin %s has version %u, this service loads the "
                     "versions %u to %u: build it for this service, or update "
                     "the service",
                     self->name, (unsigned)self->module->version,
                     OV_APP_PLUGIN_VERSION_MIN, OV_APP_PLUGIN_VERSION);
        return false;
    }

    if (!self->module->create || !self->module->free) {
        ov_log_error("plugin %s without create or free", self->name);
        return false;
    }

    // the license is the one for this name: not for a file which was renamed
    const char *name =
        dlsym(self->handle, STRING_OF(OV_APP_PLUGIN_NAME_SYMBOL));

    if (self->plugins->license && (!name || (0 != strcmp(name, self->name)))) {
        ov_log_error("plugin %s refused by license: it is named %s", self->name,
                     name ? name : "nothing (OV_APP_PLUGIN_NAME_SYMBOL)");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* @returns false if the app is not to be used: an event is there whose plugin
 * is gone. Whatever else is wrong leaves the plugin out. */
static bool load(const char *name, ov_value *config, void *data) {

    ov_app_plugins *plugins = data;

    if (!is_name(name) || !ov_value_is_object(config)) {
        ov_log_error("plugin ignored: no valid name, or its configuration is "
                     "no object");
        return true;
    }

    if (plugins->license) {
        const char *feature = ov_license_feature_for_plugin(name);
        char reason[OV_LICENSE_REASON_MAX] = {0};
        ov_license_status st = ov_license_store_check_feature(
            plugins->license, feature, 0, reason, sizeof(reason));
        if (OV_LICENSE_OK != st) {
            ov_log_error("plugin %s refused by license (feature '%s'): %s",
                         name, feature,
                         reason[0] ? reason : ov_license_status_to_string(st));
            return true;
        }
    }

    Plugin *self = calloc(1, sizeof(Plugin));
    if (!self) return false;

    self->host = plugins->host;
    self->plugins = plugins;
    self->fd = -1;
    memcpy(self->name, name, strlen(name) + 1);

    if (!open_module(self, plugins->path)) {
        plugin_free(self);
        return true;
    }

    self->data = self->module->create(&self->host, config);
    if (!self->data) {
        ov_log_error("plugin %s failed to start, left out", self->name);
        plugin_free(self);
        return true;
    }

    // freed with all of them from now on
    self->next = plugins->first;
    plugins->first = self;

    if (!add_events(self)) {
        ov_log_error("plugin %s: failed to add its events", self->name);
        return false;
    }

    ov_log_info("plugin %s started", self->name);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_app_plugins_config ov_app_plugins_config_from_value(
    const ov_value *input) {

    ov_app_plugins_config out = {0};

    const ov_value *plugins = ov_value_object_get(input, "plugins");
    const char *path =
        ov_value_get_string(ov_value_object_get(plugins, "path"));

    out.load = ov_value_object_get(plugins, "load");

    // not cut if it is too long: some other directory was used
    if (path && (strlen(path) < sizeof(out.path)))
        memcpy(out.path, path, strlen(path) + 1);
    else if (path)
        ov_log_error("config: path of the plugins is too long, ignored");

    return out;
}

/*----------------------------------------------------------------------------*/

ov_app_plugins *ov_app_plugins_create(ov_app_plugins_config config,
                                        const char *service, ov_app *app,
                                        ov_vocs_db *db, ov_event_loop *loop,
                                        void *userdata,
                                        void (*changed)(void *userdata)) {

    if (!service || !app || !loop) return NULL;

    /* A plugin which fails is rolled back: its subscriptions are removed,
     * which the workers walk without lock once events flow */
    if (ov_app_i_events_started(app)) {
        ov_log_error("plugins: app processes events already, none loaded");
        return NULL;
    }

    ov_app_plugins *self = calloc(1, sizeof(ov_app_plugins));
    if (!self) return NULL;

    atomic_init(&self->stopped, false);
    atomic_init(&self->log_calls, 0);

    self->host = (ov_app_plugin_host){.size = sizeof(ov_app_plugin_host),
                                       .service = service,
                                       .loop = loop,
                                       .app = app,
                                       .db = db,
                                       .db_changed = db_changed,
                                       .register_event = register_event,
                                       .subscribe = subscribe,
                                       .subscribe_log = subscribe_log,
                                       .subscribe_login = subscribe_login,
                                       .is_service_admin =
                                           config.is_service_admin
                                               ? is_service_admin
                                               : NULL,
                                       .licensed = (NULL != config.license)};
    memcpy(self->path, config.path, sizeof(self->path));
    self->userdata = userdata;
    self->db_changed = changed;
    self->is_service_admin = config.is_service_admin;
    self->license = config.license;

    ov_app_protect_events(app);

    if (!config.load) return self;

    if (!ov_value_is_object(config.load))
        ov_log_error("config: plugins to load are no object, ignored");
    else if (!ov_value_object_for_each((ov_value *)config.load, self, load))
        goto error;

    return self;
error:
    /* Some event of a plugin may be part of the app: it is not called any
     * more, as the caller frees the app without any client */
    ov_app_plugins_stop(self);
    return ov_app_plugins_free(self);
}

/*----------------------------------------------------------------------------*/

void ov_app_plugins_stop(ov_app_plugins *self) {

    if (!self) return;

    atomic_store(&self->stopped, true);

    // calls of tell_log within a log callback would wait for themselves
    while (0 < atomic_load(&self->log_calls)) sched_yield();

    for (Plugin *plugin = self->first; plugin; plugin = plugin->next) {

        if (plugin->stopped) continue;
        plugin->stopped = true;
        if (plugin->module->stop) plugin->module->stop(plugin->data);
    }
}

/*----------------------------------------------------------------------------*/

ov_app_plugins *ov_app_plugins_free(ov_app_plugins *self) {

    if (!self) return NULL;

    while (self->first) {

        Plugin *plugin = self->first;
        self->first = plugin->next;
        plugin_free(plugin);
    }

    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

size_t ov_app_plugins_count(const ov_app_plugins *self) {

    size_t out = 0;
    for (const Plugin *p = self ? self->first : NULL; p; p = p->next) out++;
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_app_plugins_is_loaded(const ov_app_plugins *self, const char *name) {

    if (!self || !name) return false;

    for (const Plugin *p = self->first; p; p = p->next)
        if (0 == strcmp(p->name, name)) return true;

    return false;
}
