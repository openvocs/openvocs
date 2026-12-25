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
        @file           ov_app_plugins_test.c
        @author         Markus Töpfer
        @date           2026-12-14

        Unit tests for ov_app_plugins.c. The ones of the services (ov_vocs,
        ov_core) load the same plugin.

        ------------------------------------------------------------------------
*/
#include <ov_base/ov_dir.h>
#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

#include "ov_app_test_helper.h"
#include "ov_app_plugins.c"

#include <ov_base/ov_time.h>

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <unistd.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

#define BUILT OPENVOCS_ROOT "/build/test/ov_app"

/* A plugin is loaded only from directories, up to /, nobody but root and the
 * user may write to. Where the test runs may not be one: the GitLab docker
 * executor builds with umask 0000, /tmp is one of all. The test plugin, and
 * the directories of the tests, are in g_base: the build tree if it is
 * trusted, else a directory of $HOME. Neither one: the tests which load a
 * plugin are skipped. */
static char g_base[PATH_MAX];    // "" for none
static char g_plugins[PATH_MAX]; // the test plugin in it
static bool g_base_made;         // g_base is a directory of the test

#define PLUGINS g_plugins

#define SKIP_UNTRUSTED()                                                       \
    do {                                                                       \
        if (!g_base[0]) {                                                      \
            testrun_log("no directory found writable only by root or this "    \
                        "user: %s skipped", __func__);                         \
            return testrun_log_success();                                      \
        }                                                                      \
    } while (0)

/* Whether dir and each directory above it is owned by root or the effective
 * user and writable by nobody else: what the test expects of the place it
 * runs in, taken apart from the code under test */
static bool dir_chain_is_trusted(const char *dir) {

    char path[PATH_MAX] = {0};
    if (!dir || !realpath(dir, path)) return false;

    for (;;) {

        struct stat st = {0};
        if ((0 != stat(path, &st)) || (0 != (st.st_mode & (S_IWGRP | S_IWOTH))) ||
            ((0 != st.st_uid) && (geteuid() != st.st_uid)))
            return false;

        char *slash = strrchr(path, '/');
        if (!slash || (0 == strcmp(path, "/"))) return true;

        if (slash == path) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }
    }
}

static bool copy_file(const char *from, const char *to);

static bool base_create(void) {

    snprintf(g_plugins, sizeof(g_plugins), "%s/plugins", BUILT);

    if (dir_chain_is_trusted(g_plugins)) {
        snprintf(g_base, sizeof(g_base), "%s", BUILT);
        return true;
    }

    const char *home = getenv("HOME");
    if (!dir_chain_is_trusted(home)) return true;

    if ((int)sizeof(g_base) <=
            snprintf(g_base, sizeof(g_base), "%s/ov_app_plugins_XXXXXX", home) ||
        !mkdtemp(g_base) || (0 != chmod(g_base, 0755))) {
        g_base[0] = 0;
        return false;
    }

    g_base_made = true;

    snprintf(g_plugins, sizeof(g_plugins), "%s/plugins", g_base);
    if (0 != mkdir(g_plugins, 0755)) return false;

    const char *names[] = {"ov_app_test_plugin.so", "ov_app_test_plugin_v4.so"};

    for (size_t i = 0; i < 2; i++) {

        char from[PATH_MAX] = {0};
        char to[PATH_MAX] = {0};
        snprintf(from, sizeof(from), "%s/plugins/%s", BUILT, names[i]);
        snprintf(to, sizeof(to), "%s/%s", g_plugins, names[i]);
        if (!copy_file(from, to) || (0 != chmod(to, 0755))) return false;
    }

    return true;
}

static void base_free(void) {

    if (g_base_made) ov_dir_tree_remove(g_base);
    g_base[0] = 0;
}

/* A new directory of the test in g_base (or /tmp without one) to dir */
static bool test_dir(char dir[PATH_MAX], const char *name) {

    snprintf(dir, PATH_MAX, "%s/%s_XXXXXX", g_base[0] ? g_base : "/tmp", name);
    return NULL != mkdtemp(dir);
}

/* The config of plugins of directory */
static void config_path(ov_app_plugins_config *config, const char *directory) {

    snprintf(config->path, sizeof(config->path), "%s", directory);
}

static atomic_int changes = 0;

static void cb_changed(void *userdata) {

    if (userdata == &changes) changes++;
}

/*----------------------------------------------------------------------------*/

/* the userdata of ov_app_plugins_create, and the one admin "boss" */
static bool cb_service_admin(void *userdata, const char *user) {

    return userdata && user && (0 == strcmp(user, "boss"));
}

/*----------------------------------------------------------------------------*/

/* A plugin built with the header of version 4 works as before */
int test_version_4(void) {

    testrun(!is_known_version(0));
    testrun(!is_known_version(3));
    testrun(is_known_version(4));
    testrun(is_known_version(OV_APP_PLUGIN_VERSION));
    testrun(!is_known_version(OV_APP_PLUGIN_VERSION + 1));

    SKIP_UNTRUSTED();

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin_v4\":{\"event\":\"test_event\","
        "\"public\":\"test_public\",\"subscribe\":\"hello\",\"log\":true},"
        "\"ov_app_test_plugin\":{\"event\":\"test_event_5\"}}");
    testrun(load);

    ov_app_plugins_config config = {.load = load};
    config_path(&config, PLUGINS);

    atomic_store(&changes, 0);
    ov_app_plugins *self =
        ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app,
                              NULL, f.loop, &changes, cb_changed);
    load = ov_value_free(load);
    testrun(self);
    testrun(2 == ov_app_plugins_count(self));

    const Plugin *four = self->first;
    const Plugin *five = self->first->next;
    if (4 != four->module->version) {
        four = self->first->next;
        five = self->first;
    }

    testrun(4 == four->module->version);
    testrun(5 == five->module->version);
    testrun(sizeof(ov_app_plugin_host) == five->host.size);
    testrun(OV_APP_PLUGIN_HOST_HAS(&five->host, licensed));
    testrun(!OV_APP_PLUGIN_HOST_HAS(&(ov_app_plugin_host){.size = 8}, licensed));

    /* A member of a later version comes after the reserved ones: a host of
     * version 5 has none, its size ends with them */
    testrun(sizeof(ov_app_plugin_host) ==
            offsetof(ov_app_plugin_host, reserved) +
                sizeof(five->host.reserved));
    for (size_t i = 0; i < 8; i++) testrun(!five->host.reserved[i]);

    // db_changed of the host, by the plugin of version 4
    testrun(client_send(&f, "{\"event\":\"test_public\",\"uuid\":\"1\"}"));
    ov_value *answer = client_recv(&f);
    testrun(is_success(answer, "1"));
    ov_value_free(answer);
    testrun(1 == atomic_load(&changes));

    int *calls = dlsym(four->handle, "ov_app_test_plugin_calls");
    testrun(calls);
    testrun(1 == calls[0]);

    ov_app_plugins_stop(self);
    testrun(1 == calls[1]);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create(void) {

    atomic_store(&changes, 0);

    SKIP_UNTRUSTED();

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"test_event\","
        "\"public\":\"test_public\",\"subscribe\":\"hello\"}}");
    testrun(load);

    ov_app_plugins_config config = {.load = load,
                                    .is_service_admin = cb_service_admin};
    config_path(&config, PLUGINS);
    const char *service = OV_APP_PLUGIN_SERVICE_CONTROL;

    testrun(!ov_app_plugins_create(config, NULL, f.app, NULL, f.loop, NULL,
                                    NULL));
    testrun(!ov_app_plugins_create(config, service, NULL, NULL, f.loop, NULL,
                                    NULL));
    testrun(!ov_app_plugins_create(config, service, f.app, NULL, NULL, NULL,
                                    NULL));

    ov_app_plugins *self = ov_app_plugins_create(
        config, service, f.app, NULL, f.loop, &changes, cb_changed);
    load = ov_value_free(load); // not used any more
    testrun(self);
    testrun(1 == ov_app_plugins_count(self));

    const ov_app_plugin_host *host = &self->first->host;
    testrun(0 == strcmp(service, host->service));
    testrun(f.app == host->app);
    testrun(f.loop == host->loop);
    testrun(!host->db);

    // no license store: nothing was checked
    testrun(!host->licensed);

    // the admins of the service are the ones of the service
    testrun(host->is_service_admin);
    testrun(host->is_service_admin(host, "boss"));
    testrun(!host->is_service_admin(host, "other"));
    testrun(!host->is_service_admin(host, NULL));
    testrun(!host->is_service_admin(NULL, "boss"));

    // the service is told of changes, also without somebody to be told
    testrun(client_send(&f, "{\"event\":\"test_public\",\"uuid\":\"1\"}"));
    ov_value *answer = client_recv(&f);
    testrun(is_success(answer, "1"));
    ov_value_free(answer);
    testrun(1 == atomic_load(&changes));

    // no plugins once the app processes events
    testrun(!ov_app_plugins_create((ov_app_plugins_config){0}, service, f.app,
                                   NULL, f.loop, NULL, NULL));

    self->db_changed = NULL;
    host->db_changed(host);
    host->db_changed(NULL);
    testrun(1 == atomic_load(&changes));

    // events are not replaced, and are added within create only
    testrun(!ov_app_register(f.app, "hello", &f.cap, cb_capture_event));
    testrun(!ov_app_register(f.app, "test_event", &f.cap, cb_capture_event));
    testrun(!host->register_event(host, "other", false, &f, cb_capture_event));
    testrun(!host->subscribe(host, "hello", &f, cb_capture_event));
    testrun(!ov_app_is_registered(f.app, "other"));

    ov_app_plugins_stop(self);
    ov_app_plugins_stop(self);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    // nothing to be done
    ov_app_plugins_stop(NULL);
    testrun(!ov_app_plugins_free(NULL));
    testrun(0 == ov_app_plugins_count(NULL));
    testrun(!ov_app_plugins_is_loaded(NULL, "some"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_log(void) {

    SKIP_UNTRUSTED();

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"test_event\",\"log\":true}}");
    ov_value *daemon = ov_value_json_decode("{\"name\":\"one\"}");
    ov_value *messages = ov_value_json_decode(
        "[{\"uuid\":\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11\",\"time\":\"t\","
        "\"host\":\"h\",\"application\":\"a\",\"pid\":1,"
        "\"level\":\"info\",\"file\":\"f\",\"function\":\"g\","
        "\"line\":2,\"message\":\"m\"},{\"message\":\"not valid\"}]");
    testrun(load && daemon && messages);

    ov_app_plugins_config config = {.load = load};
    config_path(&config, PLUGINS);

    // the vocs gets none
    ov_app_plugins *self =
        ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_VOCS, f.app, NULL,
                              f.loop, NULL, NULL);
    testrun(self);
    testrun(0 == ov_app_plugins_count(self));
    ov_app_plugins_tell_log(self, daemon, messages);
    testrun(!ov_app_plugins_free(self));

    self = ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app,
                                 NULL, f.loop, NULL, NULL);
    testrun(1 == ov_app_plugins_count(self));

    const atomic_int *logs =
        dlsym(self->first->handle, "ov_app_test_plugin_logs");
    testrun(logs);
    testrun(0 == atomic_load(logs));

    ov_app_plugins_tell_log(self, daemon, messages);
    testrun(1 == atomic_load(logs));
    ov_app_plugins_tell_log(self, daemon, NULL);
    ov_app_plugins_tell_log(NULL, daemon, messages);
    testrun(1 == atomic_load(logs));

    // the test plugin gets the logins as well
    const atomic_int *logins =
        dlsym(self->first->handle, "ov_app_test_plugin_logins");
    testrun(logins);
    ov_app_i_login_tell(f.app, f.conn, "alice", OV_APP_LOGIN_PASSWORD,
                        OV_APP_LOGIN_REJECTED);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == atomic_load(logins)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, 5000);
    testrun(1 == atomic_load(logins));

    // within create only
    const ov_app_plugin_host *host = &self->first->host;
    testrun(!host->subscribe_login(host, &f, self->first->login.callback));
    testrun(!host->subscribe_log(host, &f, self->first->log.callback));

    // once stopped, tell_log does not invoke plugin callbacks
    ov_app_plugins_stop(self);
    ov_app_plugins_tell_log(self, daemon, messages);
    testrun(1 == atomic_load(logs));

    ov_value_free(load);
    ov_value_free(daemon);
    ov_value_free(messages);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_app_plugins *plugins;
    const ov_value *daemon;
    const ov_value *messages;
    atomic_bool done;

} Teller;

static void *tell_again_and_again(void *arg) {

    Teller *teller = arg;
    while (!atomic_load(&teller->done))
        ov_app_plugins_tell_log(teller->plugins, teller->daemon,
                                teller->messages);
    return NULL;
}

/* Threads tell log messages without pause: stop is not kept waiting, and no
 * message reaches a plugin once stop returned */
int test_log_stop_while_telling(void) {

    SKIP_UNTRUSTED();

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"test_event\",\"log\":true}}");
    ov_value *daemon = ov_value_json_decode("{\"name\":\"one\"}");
    ov_value *messages = ov_value_json_decode(
        "[{\"uuid\":\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11\",\"time\":\"t\","
        "\"host\":\"h\",\"application\":\"a\",\"pid\":1,"
        "\"level\":\"info\",\"file\":\"f\",\"function\":\"g\","
        "\"line\":2,\"message\":\"m\"}]");
    testrun(load && daemon && messages);

    ov_app_plugins_config config = {.load = load};
    config_path(&config, PLUGINS);
    ov_app_plugins *self =
        ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app,
                              NULL, f.loop, NULL, NULL);
    testrun(1 == ov_app_plugins_count(self));

    const atomic_int *logs =
        dlsym(self->first->handle, "ov_app_test_plugin_logs");
    testrun(logs);

    Teller teller = {.plugins = self, .daemon = daemon, .messages = messages};
    atomic_init(&teller.done, false);

    pthread_t threads[4];
    for (size_t i = 0; i < 4; i++)
        testrun(0 == pthread_create(&threads[i], NULL, tell_again_and_again,
                                    &teller));

    while (1000 > atomic_load(logs)) sched_yield();

    uint64_t start = ov_time_get_current_time_usecs();
    ov_app_plugins_stop(self);
    uint64_t took = ov_time_get_current_time_usecs() - start;
    int after_stop = atomic_load(logs);

    // the threads go on telling for a while
    usleep(50 * 1000);
    atomic_store(&teller.done, true);
    for (size_t i = 0; i < 4; i++) pthread_join(threads[i], NULL);

    testrun(after_stop == atomic_load(logs));
    testrun(took < 1000 * 1000);
    testrun(0 == atomic_load(&self->log_calls));

    ov_value_free(load);
    ov_value_free(daemon);
    ov_value_free(messages);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_config_from_value(void) {

    ov_app_plugins_config config = ov_app_plugins_config_from_value(NULL);
    testrun(!config.load);
    testrun(0 == config.path[0]);

    ov_value *input = ov_value_json_decode(
        "{\"plugins\":{\"path\":\"/some\",\"load\":{\"a\":{}}}}");
    testrun(input);
    config = ov_app_plugins_config_from_value(input);
    testrun(0 == strcmp("/some", config.path));
    testrun(config.load == ov_value_pointer_get(input, "/plugins/load"));

    // not cut
    char path[PATH_MAX + 1] = {0};
    memset(path, 'a', PATH_MAX);
    testrun(ov_value_object_set(ov_value_object_get(input, "plugins"), "path",
                                ov_value_string(path)));
    config = ov_app_plugins_config_from_value(input);
    testrun(0 == config.path[0]);

    ov_value_free(input);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_is_name(void) {

    char name[NAME_MAX_LENGTH + 2] = {0};

    testrun(is_name("some_Plugin-1"));
    testrun(!is_name(""));
    testrun(!is_name("."));
    testrun(!is_name("a/b"));
    testrun(!is_name("a b"));

    memset(name, 'a', NAME_MAX_LENGTH);
    testrun(is_name(name));
    name[NAME_MAX_LENGTH] = 'a';
    testrun(!is_name(name));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_license_gating(void) {

    // the key of the test is not used then
    if (ov_license_is_key_embedded()) return testrun_log_success();
    SKIP_UNTRUSTED();

    char dir[PATH_MAX] = {0};
    testrun(test_dir(dir, "lic"));
    testrun(0 == chmod(dir, 0755));

    char priv_path[PATH_MAX] = {0}, pub_path[PATH_MAX] = {0};
    snprintf(priv_path, sizeof(priv_path), "%s/priv.pem", dir);
    snprintf(pub_path, sizeof(pub_path), "%s/pub.pem", dir);
    testrun(ov_license_keygen_files(priv_path, pub_path));

    ov_license_store_config lcfg = {0};
    snprintf(lcfg.dir, sizeof(lcfg.dir), "%s/store", dir);
    snprintf(lcfg.public_key, sizeof(lcfg.public_key), "%s", pub_path);
    ov_license_store *store = ov_license_store_create(lcfg);
    testrun(store);

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"lic_event\","
        "\"public\":\"lic_public\",\"subscribe\":\"hello\"}}");
    testrun(load);

    // 1. Without license: plugin MUST NOT be loaded (blocked before dlopen)
    ov_app_plugins_config config = {.load = load, .license = store};
    config_path(&config, PLUGINS);
    ov_app_plugins *self = ov_app_plugins_create(
        config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app, NULL, f.loop, NULL, NULL);
    testrun(self);
    testrun(0 == ov_app_plugins_count(self));
    testrun(!ov_app_is_registered(f.app, "lic_event"));
    ov_app_plugins_stop(self);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    // 2. Install valid license granting "ov_app_test_plugin" -> plugin loads!
    FILE *fp = fopen(priv_path, "r");
    testrun(fp);
    char priv_pem[4096] = {0};
    size_t n = fread(priv_pem, 1, sizeof(priv_pem) - 1, fp);
    fclose(fp);
    testrun(n > 0);

    ov_license lic = {0};
    lic.version = OV_LICENSE_FORMAT_VERSION;
    snprintf(lic.id, sizeof(lic.id), "LIC-PLUG-1");
    snprintf(lic.customer, sizeof(lic.customer), "Plugin Test");
    lic.issued_at = (int64_t)time(NULL);
    lic.not_before = lic.issued_at - 60;
    lic.expires_at = lic.issued_at + 3600;
    snprintf(lic.features[0], OV_LICENSE_FEATURE_MAX, "ov_app_test_plugin");
    lic.feature_count = 1;

    char *signed_json = NULL;
    testrun(ov_license_sign(&lic, priv_pem, &signed_json));
    testrun(OV_LICENSE_OK ==
            ov_license_store_install(store, signed_json, lic.issued_at));
    free(signed_json);

    testrun(fixture_setup(&f, NULL, 500000));
    self = ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app,
                                 NULL, f.loop, NULL, NULL);
    testrun(self);
    testrun(1 == ov_app_plugins_count(self));
    testrun(ov_app_is_registered(f.app, "lic_event"));
    testrun(self->first->host.licensed);
    ov_app_plugins_stop(self);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    // a plugin with the name of another one, which is licensed
    char other[PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/siem.so", dir);
    char target[PATH_MAX] = {0};
    snprintf(target, sizeof(target), "%s/ov_app_test_plugin.so", PLUGINS);
    testrun(0 == symlink(target, other));
    snprintf(lic.id, sizeof(lic.id), "LIC-PLUG-2");
    snprintf(lic.features[1], OV_LICENSE_FEATURE_MAX, "siem");
    lic.feature_count = 2;
    testrun(ov_license_sign(&lic, priv_pem, &signed_json));
    testrun(OV_LICENSE_OK ==
            ov_license_store_install(store, signed_json, lic.issued_at));
    free(signed_json);

    ov_value *renamed = ov_value_json_decode(
        "{\"siem\":{\"event\":\"lic_event\",\"public\":\"lic_public\","
        "\"subscribe\":\"hello\"}}");
    ov_app_plugins_config other_config = {.load = renamed, .license = store};
    memcpy(other_config.path, dir, strlen(dir) + 1);

    for (size_t i = 0; i < 2; i++) {

        testrun(fixture_setup(&f, NULL, 500000));
        self = ov_app_plugins_create(other_config, OV_APP_PLUGIN_SERVICE_CONTROL,
                                     f.app, NULL, f.loop, NULL, NULL);
        testrun(self);
        testrun(i == ov_app_plugins_count(self));
        ov_app_plugins_stop(self);
        fixture_teardown(&f);
        testrun(!ov_app_plugins_free(self));

        // without licenses the name does not matter
        other_config.license = NULL;
    }
    ov_value_free(renamed);

    // 3. Reject license -> plugin refused again
    testrun(ov_license_store_reject_id(store, "LIC-PLUG-2", "revoked"));
    testrun(fixture_setup(&f, NULL, 500000));
    self = ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app,
                                 NULL, f.loop, NULL, NULL);
    testrun(self);
    testrun(0 == ov_app_plugins_count(self));
    ov_app_plugins_stop(self);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    ov_value_free(load);
    store = ov_license_store_free(store);
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Plugins loaded from dir, by a fresh app */
static size_t loaded_from(const char *dir) {

    FIXTURE(f);
    if (!fixture_setup(&f, NULL, 500000)) return 99;

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"rights_event\","
        "\"public\":\"rights_public\",\"subscribe\":\"hello\"}}");

    ov_app_plugins_config config = {.load = load};
    memcpy(config.path, dir, strlen(dir) + 1);

    ov_app_plugins *self = ov_app_plugins_create(
        config, OV_APP_PLUGIN_SERVICE_CONTROL, f.app, NULL, f.loop, NULL, NULL);

    size_t count = self ? ov_app_plugins_count(self) : 99;

    ov_app_plugins_stop(self);
    fixture_teardown(&f);
    ov_app_plugins_free(self);
    ov_value_free(load);

    return count;
}

/*----------------------------------------------------------------------------*/

static bool copy_file(const char *from, const char *to) {

    FILE *in = fopen(from, "rb");
    FILE *out = fopen(to, "wb");
    bool ok = in && out;
    char buffer[4096];
    size_t n = 0;

    while (ok && (0 < (n = fread(buffer, 1, sizeof(buffer), in))))
        ok = (n == fwrite(buffer, 1, n, out));

    if (in) fclose(in);
    if (out && (0 != fclose(out))) ok = false;
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_file_rights(void) {

    SKIP_UNTRUSTED();

    char dir[PATH_MAX] = {0};
    testrun(test_dir(dir, "rights"));

    char plugin[PATH_MAX] = {0};
    snprintf(plugin, sizeof(plugin), "%s/ov_app_test_plugin.so", PLUGINS);

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/ov_app_test_plugin.so", dir);
    testrun(copy_file(plugin, path));

    // a file and a directory of this user, nobody else may write: loaded
    testrun(0 == chmod(dir, 0755));
    testrun(0 == chmod(path, 0755));
    testrun(1 == loaded_from(dir));

    // the group may write to the file
    testrun(0 == chmod(path, 0775));
    testrun(0 == loaded_from(dir));

    // others may write to the file
    testrun(0 == chmod(path, 0757));
    testrun(0 == loaded_from(dir));

    // the group or others may write to the directory
    testrun(0 == chmod(path, 0755));
    testrun(0 == chmod(dir, 0775));
    testrun(0 == loaded_from(dir));
    testrun(0 == chmod(dir, 01777));
    testrun(0 == loaded_from(dir));

    testrun(0 == chmod(dir, 0700));
    testrun(1 == loaded_from(dir));

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whoever may write to a directory above the one of the plugin may replace
 * it as well: each one up to / is checked */
int test_parent_rights(void) {

    SKIP_UNTRUSTED();

    char top[PATH_MAX] = {0};
    testrun(test_dir(top, "parents"));
    testrun(0 == chmod(top, 0755));

    char dir[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    char plugin[PATH_MAX] = {0};
    snprintf(dir, sizeof(dir), "%s/a/b", top);
    snprintf(path, sizeof(path), "%s/a", top);
    testrun(0 == mkdir(path, 0755));
    testrun(0 == mkdir(dir, 0755));
    snprintf(path, sizeof(path), "%s/ov_app_test_plugin.so", dir);
    snprintf(plugin, sizeof(plugin), "%s/ov_app_test_plugin.so", PLUGINS);
    testrun(copy_file(plugin, path));
    testrun(0 == chmod(path, 0755));
    testrun(1 == loaded_from(dir));

    // the group or others may write to a parent, or to the one above it
    snprintf(path, sizeof(path), "%s/a", top);
    testrun(0 == chmod(path, 0775));
    testrun(0 == loaded_from(dir));
    testrun(0 == chmod(path, 0757));
    testrun(0 == loaded_from(dir));
    testrun(0 == chmod(path, 0755));
    testrun(0 == chmod(top, 0777));
    testrun(0 == loaded_from(dir));
    testrun(0 == chmod(top, 0755));
    testrun(1 == loaded_from(dir));

    /* A link to the directory, in a directory others may write to: the
     * directory linked to is the one checked and loaded from */
    char untrusted[PATH_MAX] = {0};
    char link[PATH_MAX] = {0};
    snprintf(untrusted, sizeof(untrusted), "%s/open", top);
    testrun(0 == mkdir(untrusted, 0755));
    snprintf(link, sizeof(link), "%s/link", untrusted);
    testrun(0 == symlink(dir, link));
    testrun(1 == loaded_from(link));

    // a link to a plugin of a directory others may write to
    char other[PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/other", top);
    testrun(0 == mkdir(other, 0755));
    snprintf(path, sizeof(path), "%s/ov_app_test_plugin.so", untrusted);
    testrun(copy_file(plugin, path));
    testrun(0 == chmod(path, 0755));
    snprintf(link, sizeof(link), "%s/ov_app_test_plugin.so", other);
    testrun(0 == symlink(path, link));
    testrun(1 == loaded_from(other));
    testrun(0 == chmod(untrusted, 0777));
    testrun(0 == loaded_from(other));
    testrun(0 == chmod(untrusted, 0755));

    testrun(ov_dir_tree_remove(top));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_two_plugins(void) {

    SKIP_UNTRUSTED();

    char dir[PATH_MAX] = {0};
    testrun(test_dir(dir, "two"));
    testrun(0 == chmod(dir, 0755));

    char plugin[PATH_MAX] = {0};
    snprintf(plugin, sizeof(plugin), "%s/ov_app_test_plugin.so", PLUGINS);

    // two files, so two objects, each with its own state
    char one[PATH_MAX] = {0};
    char two[PATH_MAX] = {0};
    snprintf(one, sizeof(one), "%s/one.so", dir);
    snprintf(two, sizeof(two), "%s/two.so", dir);
    testrun(copy_file(plugin, one));
    testrun(copy_file(plugin, two));
    testrun(0 == chmod(one, 0755));
    testrun(0 == chmod(two, 0755));

    ov_value *load = ov_value_json_decode(
        "{\"one\":{\"event\":\"one_event\"},"
        "\"two\":{\"event\":\"two_event\"}}");

    ov_app_plugins_config config = {.load = load};
    memcpy(config.path, dir, strlen(dir) + 1);

    for (size_t i = 0; i < 2; i++) {

        FIXTURE(f);
        testrun(fixture_setup(&f, NULL, 500000));

        ov_app_plugins *self =
            ov_app_plugins_create(config, OV_APP_PLUGIN_SERVICE_CONTROL,
                                  f.app, NULL, f.loop, NULL, NULL);
        testrun(self);
        testrun(2 == ov_app_plugins_count(self));
        testrun(ov_app_is_registered(f.app, "one_event"));
        testrun(ov_app_is_registered(f.app, "two_event"));

        Plugin *a = self->first;
        Plugin *b = a->next;
        testrun(a->handle != b->handle);

        int *calls_a = dlsym(a->handle, "ov_app_test_plugin_calls");
        int *calls_b = dlsym(b->handle, "ov_app_test_plugin_calls");
        testrun(calls_a && calls_b && (calls_a != calls_b));

        /* One instance of each object at a time: created once more than
         * freed. Not created once: a dlclose which unloads nothing (asan
         * on macOS, see macos_keep_libraries_loaded of scripts/ci.sh)
         * kept the counts of the run before. */
        testrun(1 == calls_a[0] - calls_a[2]);
        testrun(1 == calls_b[0] - calls_b[2]);

        ov_app_plugins_stop(self);
        fixture_teardown(&f);
        testrun(!ov_app_plugins_free(self));
    }

    ov_value_free(load);
    testrun(0 == unlink(one));
    testrun(0 == unlink(two));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Loaded by the path (macOS, or each /proc name taken): a file which is not
 * the one checked is not opened at all */
static int test_load_checked_by_path(void) {

    SKIP_UNTRUSTED();

    char dir[PATH_MAX] = {0};
    testrun(test_dir(dir, "swapped"));
    testrun(0 == chmod(dir, 0755));

    char plugin[PATH_MAX] = {0};
    snprintf(plugin, sizeof(plugin), "%s/ov_app_test_plugin.so", PLUGINS);

    char one[PATH_MAX] = {0};
    char other[PATH_MAX] = {0};
    snprintf(one, sizeof(one), "%s/checked.so", dir);
    snprintf(other, sizeof(other), "%s/other.so", dir);
    testrun(copy_file(plugin, one));
    testrun(copy_file(plugin, other));

    struct stat st_one = {0};
    struct stat st_other = {0};
    testrun(0 == stat(one, &st_one));
    testrun(0 == stat(other, &st_other));

    struct stat now = {0};
    testrun(same_file_at(one, &st_one, &now));
    testrun(!same_file_at(one, &st_other, &now));
    testrun(!same_file_at(dir, &st_one, &now));

#if defined(__linux__)
    if (0 == access("/proc/self/fd", F_OK)) {
        testrun_log("loaded by the descriptor here: %s partly skipped",
                    __func__);
        testrun(ov_dir_tree_remove(dir));
        return testrun_log_success();
    }
#endif

    int fd = -1;

    // checked was other: one is not loaded, not even opened by the loader
    testrun(NULL == load_checked(one, &fd, &st_other));
    testrun(NULL == dlopen(one, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD));

    void *handle = load_checked(one, &fd, &st_one);
    testrun(handle);
    dlclose(handle);
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    if (!base_create()) {
        base_free();
        return -1;
    }

    /* Not unloaded: the address sanitizer of macOS takes a plugin which is
     * loaded where another one was before for the former one */
    char path[PATH_MAX + 50] = {0};
    snprintf(path, sizeof(path), "%s/ov_app_test_plugin_v4.so", PLUGINS);
    void *kept = dlopen(path, RTLD_NOW | RTLD_LOCAL);

    testrun_test(test_version_4);
    testrun_test(test_create);
    testrun_test(test_log);
    testrun_test(test_log_stop_while_telling);
    testrun_test(test_config_from_value);
    testrun_test(test_is_name);
    testrun_test(test_license_gating);
    testrun_test(test_file_rights);
    testrun_test(test_parent_rights);
    testrun_test(test_two_plugins);
    testrun_test(test_load_checked_by_path);

    if (kept) dlclose(kept);
    base_free();
    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
