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

#define PLUGINS OPENVOCS_ROOT "/build/test/ov_app/plugins"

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

int test_create(void) {

    fixture f;
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"test_event\","
        "\"public\":\"test_public\",\"subscribe\":\"hello\"}}");
    testrun(load);

    ov_app_plugins_config config = {.load = load,
                                    .path = PLUGINS,
                                    .is_service_admin = cb_service_admin};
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

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_log(void) {

    fixture f;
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

    ov_app_plugins_config config = {.load = load, .path = PLUGINS};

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
    for (int i = 0; (i < 200) && (0 == atomic_load(logins)); i++)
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

    fixture f;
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

    ov_app_plugins_config config = {.load = load, .path = PLUGINS};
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

    char dir[] = "/tmp/ov_app_plugins_lic_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char priv_path[PATH_MAX] = {0}, pub_path[PATH_MAX] = {0};
    snprintf(priv_path, sizeof(priv_path), "%s/priv.pem", dir);
    snprintf(pub_path, sizeof(pub_path), "%s/pub.pem", dir);
    testrun(ov_license_keygen_files(priv_path, pub_path));

    ov_license_store_config lcfg = {0};
    snprintf(lcfg.dir, sizeof(lcfg.dir), "%s/store", dir);
    snprintf(lcfg.public_key, sizeof(lcfg.public_key), "%s", pub_path);
    ov_license_store *store = ov_license_store_create(lcfg);
    testrun(store);

    fixture f;
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *load = ov_value_json_decode(
        "{\"ov_app_test_plugin\":{\"event\":\"lic_event\","
        "\"public\":\"lic_public\",\"subscribe\":\"hello\"}}");
    testrun(load);

    // 1. Without license: plugin MUST NOT be loaded (blocked before dlopen)
    ov_app_plugins_config config = {
        .load = load, .path = PLUGINS, .license = store};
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
    ov_app_plugins_stop(self);
    fixture_teardown(&f);
    testrun(!ov_app_plugins_free(self));

    // a plugin with the name of another one, which is licensed
    char other[PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/siem.so", dir);
    testrun(0 == symlink(PLUGINS "/ov_app_test_plugin.so", other));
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

    fixture f;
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

    char dir[] = "/tmp/ov_app_plugins_rights_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/ov_app_test_plugin.so", dir);
    testrun(copy_file(PLUGINS "/ov_app_test_plugin.so", path));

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

int test_two_plugins(void) {

    char dir[] = "/tmp/ov_app_plugins_two_XXXXXX";
    testrun(NULL != mkdtemp(dir));
    testrun(0 == chmod(dir, 0755));

    // two files, so two objects, each with its own state
    char one[PATH_MAX] = {0};
    char two[PATH_MAX] = {0};
    snprintf(one, sizeof(one), "%s/one.so", dir);
    snprintf(two, sizeof(two), "%s/two.so", dir);
    testrun(copy_file(PLUGINS "/ov_app_test_plugin.so", one));
    testrun(copy_file(PLUGINS "/ov_app_test_plugin.so", two));
    testrun(0 == chmod(one, 0755));
    testrun(0 == chmod(two, 0755));

    ov_value *load = ov_value_json_decode(
        "{\"one\":{\"event\":\"one_event\"},"
        "\"two\":{\"event\":\"two_event\"}}");

    ov_app_plugins_config config = {.load = load};
    memcpy(config.path, dir, strlen(dir) + 1);

    for (size_t i = 0; i < 2; i++) {

        fixture f;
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

int all_tests(void) {

    testrun_init();
    testrun_test(test_create);
    testrun_test(test_log);
    testrun_test(test_log_stop_while_telling);
    testrun_test(test_config_from_value);
    testrun_test(test_is_name);
    testrun_test(test_license_gating);
    testrun_test(test_file_rights);
    testrun_test(test_two_plugins);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
