/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_callback_test.c
        @author         Markus Töpfer

        @date           2023-03-29


        ------------------------------------------------------------------------
*/
#include "ov_callback.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_callback_registry_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config = {0};

    testrun(!ov_callback_registry_create(config));
    config.loop = loop;

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);
    testrun(reg->data);
    testrun(OV_CALLBACK_TIMEOUT_DEFAULT_USEC == reg->config.timeout_usec);
    testrun(OV_CALLBACK_DEFAULT_CACHE_SIZE == reg->config.cache_size);
    testrun(reg->timer_id != OV_TIMER_INVALID);

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_free(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config =
        (ov_callback_registry_config){.loop = loop};

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);
    testrun(NULL == ov_callback_registry_free(reg));

    reg = ov_callback_registry_create(config);
    testrun(reg);

    void *data = calloc(1, 1000);

    testrun(ov_callback_registry_register(
        reg, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(ov_callback_registry_register(
        reg, "a-b",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(ov_callback_registry_register(
        reg, "a-b-c",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));

    data = ov_data_pointer_free(data);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_cast(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config =
        (ov_callback_registry_config){.loop = loop};

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);
    testrun(ov_callback_registry_cast(reg));
    testrun(reg->magic_bytes == OV_CALLBACK_REGISTRY_MAGIC_BYTES);

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_register(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config =
        (ov_callback_registry_config){.loop = loop};

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);

    void *data = calloc(1, 1000);

    testrun(!ov_callback_registry_register(
        NULL, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(!ov_callback_registry_register(
        reg, NULL,
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(!ov_callback_registry_register(
        reg, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        0));

    testrun(ov_callback_registry_register(
        reg, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(1 == ov_dict_count(reg->data));

    // check override

    testrun(ov_callback_registry_register(
        reg, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(1 == ov_dict_count(reg->data));

    // check additional

    testrun(ov_callback_registry_register(
        reg, "b",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(2 == ov_dict_count(reg->data));

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));
    data = ov_data_pointer_free(data);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_timeout(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config = (ov_callback_registry_config){
        .loop = loop, .timeout_usec = 50 * 1000};

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);

    ov_callback cb = {.userdata = reg,
                      .function = ov_callback_registry_register};

    testrun(ov_callback_registry_register(reg, "short", cb, 10 * 1000));
    testrun(ov_callback_registry_register(reg, "long", cb,
                                          3600ULL * 1000 * 1000));

    /* created + timeout overflowed for these: gone at the first check */

    testrun(ov_callback_registry_register(reg, "unlimited", cb,
                                          OV_CALLBACK_TIMEOUT_UNLIMITED));
    testrun(ov_callback_registry_register(reg, "huge", cb, UINT64_MAX - 1));
    testrun(ov_callback_registry_register(reg, "huge2", cb,
                                          UINT64_MAX - 1000 * 1000));

    testrun(5 == ov_dict_count(reg->data));

    testrun(ov_event_loop_run(loop, 200 * 1000));

    testrun(0 == ov_callback_registry_get(reg, "short").function);
    testrun(0 != ov_callback_registry_get(reg, "long").function);
    testrun(0 != ov_callback_registry_get(reg, "unlimited").function);
    testrun(0 != ov_callback_registry_get(reg, "huge").function);
    testrun(0 != ov_callback_registry_get(reg, "huge2").function);

    testrun(4 == ov_dict_count(reg->data));

    // the check itself, with a time far in the future

    ov_list *timedout = ov_linked_list_create((ov_list_config){0});
    testrun(timedout);

    struct container c = {.list = timedout, .now = UINT64_MAX};

    testrun(ov_dict_for_each(reg->data, &c, search_timedout));

    // only the one whose age is beyond its timeout by then

    testrun(1 == ov_list_count(timedout));
    TimedOut *key = ov_list_pop(timedout);
    testrun(key);
    testrun(0 == strcmp("long", key->key));
    testrun(ov_dict_get(reg->data, "long"));
    testrun(((ov_callback_data *)ov_dict_get(reg->data, "long"))->generation ==
            key->generation);
    key = ov_data_pointer_free(key);
    testrun(0 == ov_list_count(timedout));

    // a clock that went backwards times nothing out

    c.now = 0;
    testrun(ov_dict_for_each(reg->data, &c, search_timedout));
    testrun(0 == ov_list_count(timedout));

    timedout = ov_list_free(timedout);

    testrun(reg == ov_callback_registry_unregister(reg, "unlimited").userdata);
    testrun(0 == ov_callback_registry_get(reg, "unlimited").function);

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct timeout_notes {

    ov_callback_registry *reg;
    int calls;
    char key[32];
    void *userdata;
    bool register_again;
    bool free_registry;
};

static void note_timeout(void *userdata, const char *key, ov_callback cb) {

    struct timeout_notes *n = userdata;
    if (!n || !key)
        return;

    n->calls++;
    snprintf(n->key, sizeof(n->key), "%s", key);
    n->userdata = cb.userdata;

    // removed already
    if (0 != ov_callback_registry_get(n->reg, key).function)
        n->calls += 1000;

    if (n->register_again) {
        n->register_again = false;
        ov_callback_registry_register(n->reg, key, cb,
                                      OV_CALLBACK_TIMEOUT_UNLIMITED);
    }

    if (n->free_registry)
        n->reg = ov_callback_registry_free(n->reg);
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_set_timeout_callback(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_callback_registry *reg = ov_callback_registry_create(
        (ov_callback_registry_config){.loop = loop, .timeout_usec = 20 * 1000});
    testrun(reg);

    struct timeout_notes n = {.reg = reg};

    testrun(!ov_callback_registry_set_timeout_callback(NULL, &n, note_timeout));
    testrun(ov_callback_registry_set_timeout_callback(reg, &n, note_timeout));

    ov_callback cb = {.userdata = &n, .function = ov_callback_registry_register};

    // without a timeout: not called
    testrun(ov_callback_registry_register(reg, "long", cb,
                                          3600ULL * 1000 * 1000));
    testrun(ov_event_loop_run(loop, 60 * 1000));
    testrun(0 == n.calls);

    // timed out: called once, with the key and the callback, removed before
    testrun(ov_callback_registry_register(reg, "short", cb, 1000));
    testrun(ov_event_loop_run(loop, 100 * 1000));
    testrun(1 == n.calls);
    testrun(0 == strcmp("short", n.key));
    testrun(&n == n.userdata);
    testrun(0 == ov_callback_registry_get(reg, "short").function);
    testrun(0 != ov_callback_registry_get(reg, "long").function);

    // the notification may register the key again
    n.calls = 0;
    n.register_again = true;
    testrun(ov_callback_registry_register(reg, "again", cb, 1000));
    testrun(ov_event_loop_run(loop, 100 * 1000));
    testrun(1 == n.calls);
    testrun(0 != ov_callback_registry_get(reg, "again").function);

    // without a notification set: dropped as before
    testrun(ov_callback_registry_set_timeout_callback(reg, NULL, NULL));
    n.calls = 0;
    testrun(ov_callback_registry_register(reg, "dropped", cb, 1000));
    testrun(ov_event_loop_run(loop, 100 * 1000));
    testrun(0 == n.calls);
    testrun(0 == ov_callback_registry_get(reg, "dropped").function);

    /* the notification may free the registry: no further notification,
     * freed once the check is done */
    testrun(ov_callback_registry_set_timeout_callback(reg, &n, note_timeout));
    n.free_registry = true;
    testrun(ov_callback_registry_register(reg, "one", cb, 1000));
    testrun(ov_callback_registry_register(reg, "two", cb, 1000));
    testrun(ov_event_loop_run(loop, 100 * 1000));
    testrun(1 == n.calls);
    testrun(NULL == n.reg);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct other_notes {

    ov_callback_registry *reg;
    int calls;
    int fresh;
};

/* registers the other of the keys "a" and "b" again */
static void note_register_other(void *userdata, const char *key,
                                ov_callback cb) {

    struct other_notes *n = userdata;
    UNUSED(cb);
    if (!n || !key)
        return;

    n->calls++;

    const char *other = (0 == strcmp(key, "a")) ? "b" : "a";

    if (1 == n->calls)
        ov_callback_registry_register(
            n->reg, other,
            (ov_callback){.userdata = &n->fresh,
                          .function = ov_callback_registry_register},
            3600ULL * 1000 * 1000);
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_timeout_register_other(void) {

    /* Both keys time out within one check. The notification of the first
     * one registers the second one again: the callback registered then was
     * removed and notified as timed out, the timeouts were kept by key. */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_callback_registry *reg = ov_callback_registry_create(
        (ov_callback_registry_config){.loop = loop, .timeout_usec = 20 * 1000});
    testrun(reg);

    struct other_notes n = {.reg = reg};
    testrun(ov_callback_registry_set_timeout_callback(reg, &n,
                                                      note_register_other));

    ov_callback cb = {.userdata = &n, .function = ov_callback_registry_register};
    testrun(ov_callback_registry_register(reg, "a", cb, 1000));
    testrun(ov_callback_registry_register(reg, "b", cb, 1000));

    testrun(ov_event_loop_run(loop, 100 * 1000));

    // one timed out, the other one is the callback registered again
    testrun(1 == n.calls);
    testrun(1 == ov_dict_count(reg->data));

    ov_callback a = ov_callback_registry_get(reg, "a");
    ov_callback b = ov_callback_registry_get(reg, "b");
    testrun((&n.fresh == a.userdata) || (&n.fresh == b.userdata));

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_unregister(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config =
        (ov_callback_registry_config){.loop = loop};

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);

    void *data = calloc(1, 1000);

    testrun(ov_callback_registry_register(
        reg, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(1 == ov_dict_count(reg->data));

    // check unregister

    testrun(1 == ov_dict_count(reg->data));

    ov_callback cb = ov_callback_registry_unregister(reg, "a");

    testrun(0 == ov_dict_count(reg->data));
    testrun(cb.userdata == data);
    testrun(cb.function == ov_callback_registry_register);

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));
    data = ov_data_pointer_free(data);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_callback_registry_get(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_callback_registry_config config =
        (ov_callback_registry_config){.loop = loop};

    ov_callback_registry *reg = ov_callback_registry_create(config);
    testrun(reg);

    void *data = calloc(1, 1000);

    testrun(ov_callback_registry_register(
        reg, "a",
        (ov_callback){.userdata = data,
                      .function = ov_callback_registry_register},
        OV_CALLBACK_TIMEOUT_DEFAULT_USEC));

    testrun(1 == ov_dict_count(reg->data));

    // check unregister

    testrun(1 == ov_dict_count(reg->data));

    ov_callback cb = ov_callback_registry_get(reg, "a");

    testrun(1 == ov_dict_count(reg->data));
    testrun(cb.userdata == data);
    testrun(cb.function == ov_callback_registry_register);

    cb = ov_callback_registry_get(reg, "a");

    testrun(1 == ov_dict_count(reg->data));
    testrun(cb.userdata == data);
    testrun(cb.function == ov_callback_registry_register);

    cb = ov_callback_registry_get(reg, "a");

    testrun(1 == ov_dict_count(reg->data));
    testrun(cb.userdata == data);
    testrun(cb.function == ov_callback_registry_register);

    cb = ov_callback_registry_get(reg, "a");

    testrun(1 == ov_dict_count(reg->data));
    testrun(cb.userdata == data);
    testrun(cb.function == ov_callback_registry_register);

    testrun(NULL == ov_callback_registry_free(reg));
    testrun(NULL == ov_event_loop_free(loop));
    data = ov_data_pointer_free(data);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_callback_registry_create);
    testrun_test(test_ov_callback_registry_free);
    testrun_test(test_ov_callback_registry_cast);

    testrun_test(test_ov_callback_registry_register);
    testrun_test(test_ov_callback_registry_timeout);
    testrun_test(test_ov_callback_registry_set_timeout_callback);
    testrun_test(test_ov_callback_registry_timeout_register_other);
    testrun_test(test_ov_callback_registry_unregister);
    testrun_test(test_ov_callback_registry_get);

    ov_registered_cache_free_all();
    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
