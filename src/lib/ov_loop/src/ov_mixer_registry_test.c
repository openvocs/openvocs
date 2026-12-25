/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_registry_test.c
        @author         Töpfer, Markus

        @date           2026-01-14


        ------------------------------------------------------------------------
*/
#include "ov_mixer_registry.c"
#include <ov_test/testrun.h>
#include <pthread.h>
#include <stdatomic.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_case(void) {
    testrun(1 == 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_acquire_twice(void) {

    /* A user who acquired a mixer twice got two mixers. The release freed
     * one of them, the other one stayed in use forever. */

    ov_mixer_registry *reg =
        ov_mixer_registry_create((ov_mixer_registry_config){0});
    testrun(reg);

    ov_socket_data remote = {0};

    testrun(ov_mixer_registry_register_mixer(reg, 5, &remote));
    testrun(ov_mixer_registry_register_mixer(reg, 6, &remote));

    ov_mixer_data first = ov_mixer_registry_acquire_user(reg, "user1");
    testrun(0 != first.socket);

    ov_mixer_data second = ov_mixer_registry_acquire_user(reg, "user1");
    testrun(second.socket == first.socket);
    testrun(0 == strcmp(second.user, "user1"));

    ov_mixer_registry_count count = ov_mixer_registry_count_mixers(reg);
    testrun(2 == count.mixers);
    testrun(1 == count.used);

    testrun(ov_mixer_registry_get_user(reg, "user1").socket == first.socket);

    testrun(ov_mixer_registry_release_user(reg, "user1"));

    count = ov_mixer_registry_count_mixers(reg);
    testrun(2 == count.mixers);
    testrun(0 == count.used);

    // both mixers are available again
    testrun(0 != ov_mixer_registry_acquire_user(reg, "user2").socket);
    testrun(0 != ov_mixer_registry_acquire_user(reg, "user3").socket);
    testrun(0 == ov_mixer_registry_acquire_user(reg, "user4").socket);

    // a user unknown has no mixer
    testrun(0 == ov_mixer_registry_get_user(reg, "user4").socket);
    testrun(ov_mixer_registry_release_user(reg, "user4"));

    count = ov_mixer_registry_count_mixers(reg);
    testrun(2 == count.used);

    // a mixer which is gone frees its user
    int socket = ov_mixer_registry_get_user(reg, "user2").socket;
    testrun(ov_mixer_registry_unregister_mixer(reg, socket));
    testrun(0 == ov_mixer_registry_get_user(reg, "user2").socket);
    testrun(1 == ov_dict_count(reg->users));

    // a mixer registered again is not in use
    socket = ov_mixer_registry_get_user(reg, "user3").socket;
    testrun(ov_mixer_registry_register_mixer(reg, socket, &remote));
    testrun(0 == ov_mixer_registry_get_user(reg, "user3").socket);
    testrun(0 == ov_dict_count(reg->users));
    count = ov_mixer_registry_count_mixers(reg);
    testrun(1 == count.mixers);
    testrun(0 == count.used);

    testrun(NULL == ov_mixer_registry_free(reg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_user_length(void) {

    /* A uuid of OV_HOST_NAME_MAX bytes was stored without the terminating
     * zero, the release cleared one byte more than the user has. */

    ov_mixer_registry *reg =
        ov_mixer_registry_create((ov_mixer_registry_config){0});
    testrun(reg);

    ov_socket_data remote = {0};
    testrun(ov_mixer_registry_register_mixer(reg, 5, &remote));

    char uuid[OV_HOST_NAME_MAX + 1] = {0};
    memset(uuid, 'a', OV_HOST_NAME_MAX);

    testrun(0 == ov_mixer_registry_acquire_user(reg, uuid).socket);
    testrun(0 == ov_mixer_registry_acquire_user(reg, "").socket);
    testrun(0 == ov_mixer_registry_count_mixers(reg).used);

    uuid[OV_HOST_NAME_MAX - 1] = 0;

    ov_mixer_data data = ov_mixer_registry_acquire_user(reg, uuid);
    testrun(5 == data.socket);
    testrun(0 == strcmp(data.user, uuid));
    testrun(5 == ov_mixer_registry_get_user(reg, uuid).socket);
    testrun(ov_mixer_registry_release_user(reg, uuid));
    testrun(0 == ov_mixer_registry_count_mixers(reg).used);

    testrun(NULL == ov_mixer_registry_free(reg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int check_parameter_and_lock(void) {

    ov_mixer_registry *reg = ov_mixer_registry_create(
        (ov_mixer_registry_config){.limits.threadlock_timeout_usec = 1000});
    testrun(reg);
    testrun(NULL == ov_mixer_registry_free(NULL));

    ov_socket_data remote = {.host = "127.0.0.1", .port = 4444};

    testrun(!ov_mixer_registry_register_mixer(NULL, 5, &remote));
    testrun(!ov_mixer_registry_register_mixer(reg, 5, NULL));
    testrun(!ov_mixer_registry_register_mixer(reg, 0, &remote));
    testrun(!ov_mixer_registry_register_mixer(reg, -1, &remote));
    testrun(!ov_mixer_registry_unregister_mixer(NULL, 5));
    testrun(!ov_mixer_registry_unregister_mixer(reg, 0));
    testrun(!ov_mixer_registry_unregister_mixer(reg, -1));
    testrun(0 == ov_mixer_registry_get_socket(reg, 0).socket);
    testrun(0 == ov_mixer_registry_get_socket(reg, -1).socket);

    /* Non-registry pointer rejected via magic-byte check */
    uint16_t fake = 0;
    testrun((void *)&fake ==
            (void *)ov_mixer_registry_free((ov_mixer_registry *)&fake));
    testrun(!ov_mixer_registry_register_mixer((ov_mixer_registry *)&fake, 5,
                                              &remote));
    testrun(0 == ov_mixer_registry_count_mixers((ov_mixer_registry *)&fake)
                     .mixers);
    testrun(0 == ov_mixer_registry_acquire_user(NULL, "user").socket);
    testrun(0 == ov_mixer_registry_acquire_user(reg, NULL).socket);
    testrun(0 == ov_mixer_registry_get_user(NULL, "user").socket);
    testrun(0 == ov_mixer_registry_get_user(reg, NULL).socket);
    testrun(0 == ov_mixer_registry_get_socket(NULL, 5).socket);
    testrun(!ov_mixer_registry_release_user(NULL, "user"));
    testrun(!ov_mixer_registry_release_user(reg, NULL));
    testrun(0 == ov_mixer_registry_count_mixers(NULL).mixers);
    testrun(0 == ov_mixer_registry_count_mixers(reg).mixers);

    // no mixer: nothing to acquire
    testrun(0 == ov_mixer_registry_acquire_user(reg, "user").socket);
    testrun(0 == ov_dict_count(reg->users));
    testrun(0 == ov_mixer_registry_get_socket(reg, 5).socket);

    // names which are too long
    char long_name[OV_HOST_NAME_MAX + 300] = {0};
    memset(long_name, 'a', sizeof(long_name) - 1);
    testrun(0 == ov_mixer_registry_get_user(reg, long_name).socket);
    testrun(!ov_mixer_registry_release_user(reg, long_name));

    /* A mixer registered is known with its remote, without user */

    testrun(ov_mixer_registry_register_mixer(reg, 5, &remote));

    ov_mixer_data data = ov_mixer_registry_get_socket(reg, 5);
    testrun(5 == data.socket);
    testrun(0 == data.user[0]);
    testrun(4444 == data.remote.port);
    testrun(0 == strcmp("127.0.0.1", data.remote.host));

    data = ov_mixer_registry_acquire_user(reg, "user");
    testrun(5 == data.socket);
    testrun(0 == strcmp("user", data.user));
    testrun(4444 == data.remote.port);

    data = ov_mixer_registry_get_socket(reg, 5);
    testrun(0 == strcmp("user", data.user));

    data = ov_mixer_registry_get_user(reg, "user");
    testrun(5 == data.socket);
    testrun(4444 == data.remote.port);

    /* The registry is locked by somebody else: nothing is done */

    testrun(ov_thread_lock_try_lock(&reg->lock));

    testrun(!ov_mixer_registry_register_mixer(reg, 6, &remote));
    testrun(!ov_mixer_registry_unregister_mixer(reg, 5));
    testrun(0 == ov_mixer_registry_acquire_user(reg, "user").socket);
    testrun(0 == ov_mixer_registry_acquire_user(reg, "other").socket);
    testrun(0 == ov_mixer_registry_get_user(reg, "user").socket);
    testrun(0 == ov_mixer_registry_get_socket(reg, 5).socket);
    testrun(!ov_mixer_registry_release_user(reg, "user"));
    testrun(0 == ov_mixer_registry_count_mixers(reg).mixers);

    testrun(ov_thread_lock_unlock(&reg->lock));

    ov_mixer_registry_count count = ov_mixer_registry_count_mixers(reg);
    testrun(1 == count.mixers);
    testrun(1 == count.used);
    testrun(5 == ov_mixer_registry_get_user(reg, "user").socket);

    /* An entry of a user whose mixer is gone or is of somebody else by
     * now: the user gets another mixer, not that one */

    ov_mixer_data *mixer = ov_dict_get(reg->sockets, (void *)(intptr_t)5);
    testrun(mixer);
    strcpy(mixer->user, "somebody");

    testrun(ov_mixer_registry_register_mixer(reg, 6, &remote));
    data = ov_mixer_registry_acquire_user(reg, "user");
    testrun(6 == data.socket);
    testrun(0 == strcmp("user", data.user));
    testrun(6 == ov_mixer_registry_get_user(reg, "user").socket);

    // a release of a user does not free the mixer of somebody else
    testrun(ov_dict_set(reg->users, ov_string_dup("stale"),
                        (void *)(intptr_t)5, NULL));
    testrun(ov_mixer_registry_release_user(reg, "stale"));
    testrun(!ov_dict_is_set(reg->users, "stale"));
    testrun(0 == strcmp("somebody",
                        ov_mixer_registry_get_socket(reg, 5).user));

    // an entry for a mixer which is gone
    testrun(ov_dict_set(reg->users, ov_string_dup("gone"),
                        (void *)(intptr_t)77, NULL));
    testrun(0 == ov_mixer_registry_get_user(reg, "gone").socket);
    testrun(0 == ov_mixer_registry_acquire_user(reg, "gone").socket);
    testrun(!ov_dict_is_set(reg->users, "gone"));
    testrun(ov_dict_set(reg->users, ov_string_dup("gone"),
                        (void *)(intptr_t)77, NULL));
    testrun(ov_mixer_registry_release_user(reg, "gone"));
    testrun(!ov_dict_is_set(reg->users, "gone"));

    count = ov_mixer_registry_count_mixers(reg);
    testrun(2 == count.mixers);
    testrun(2 == count.used);

    // a mixer unregistered which never had a user, and one unknown
    testrun(ov_mixer_registry_register_mixer(reg, 7, &remote));
    testrun(ov_mixer_registry_unregister_mixer(reg, 7));
    testrun(0 == ov_mixer_registry_get_socket(reg, 7).socket);
    testrun(1 == ov_dict_count(reg->users));

    // helpers used for each mixer
    struct container c = {0};
    testrun(find_unused_mixer(NULL, NULL, &c));
    testrun(count_sockets(NULL, NULL, &c));
    testrun(0 == c.slot);
    testrun(0 == c.user);

    testrun(NULL == ov_mixer_registry_free(reg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define STRESS_MIXERS 8
#define STRESS_WORKERS 6
#define STRESS_ROUNDS 2000
#define STRESS_CHURN_BASE 1000

struct stress {
    ov_mixer_registry *reg;
    atomic_int owner[STRESS_MIXERS + 1]; // worker + 1 holding socket i
    atomic_int errors;
    atomic_bool stop;
};

struct stress_worker {
    struct stress *stress;
    int id;
};

static void *stress_worker(void *arg) {

    struct stress_worker *w = arg;
    struct stress *st = w->stress;
    char uuid[64];

    for (int round = 0; round < STRESS_ROUNDS; round++) {

        snprintf(uuid, sizeof(uuid), "user-%d-%d", w->id, round % 7);

        ov_mixer_data data = ov_mixer_registry_acquire_user(st->reg, uuid);
        if (0 == data.user[0])
            continue;

        if (0 != strcmp(uuid, data.user))
            atomic_fetch_add(&st->errors, 1);

        int socket = data.socket;
        bool checked = (0 < socket) && (socket <= STRESS_MIXERS);

        // a mixer of the fixed ones is assigned to one user at a time
        int none = 0;
        if (checked && !atomic_compare_exchange_strong(&st->owner[socket],
                                                       &none, w->id + 1))
            atomic_fetch_add(&st->errors, 1);

        ov_mixer_data again = ov_mixer_registry_get_user(st->reg, uuid);
        if (checked && (again.socket != socket))
            atomic_fetch_add(&st->errors, 1);

        if (checked) {
            ov_mixer_data by_socket = ov_mixer_registry_get_socket(st->reg, socket);
            if (0 != strcmp(uuid, by_socket.user))
                atomic_fetch_add(&st->errors, 1);
            atomic_store(&st->owner[socket], 0);
        }

        if (!ov_mixer_registry_release_user(st->reg, uuid) && checked)
            atomic_fetch_add(&st->errors, 1);
    }

    return NULL;
}

static void *stress_churn(void *arg) {

    struct stress *st = arg;
    ov_socket_data remote = {0};

    for (int i = 0; !atomic_load(&st->stop); i++) {
        int socket = STRESS_CHURN_BASE + (i % 4);
        ov_mixer_registry_register_mixer(st->reg, socket, &remote);
        (void)ov_mixer_registry_count_mixers(st->reg);
        ov_mixer_registry_unregister_mixer(st->reg, socket);
    }

    return NULL;
}

int check_concurrent_acquire_release(void) {

    /* acquire, look up, release of several threads, while mixers are
     * registered and unregistered: no mixer is given to two users, the
     * counts are right at the end (run with the sanitizers) */

    struct stress st = {0};
    st.reg = ov_mixer_registry_create((ov_mixer_registry_config){
        .limits.threadlock_timeout_usec = 10 * 1000 * 1000});
    testrun(st.reg);

    ov_socket_data remote = {0};
    for (int i = 1; i <= STRESS_MIXERS; i++)
        testrun(ov_mixer_registry_register_mixer(st.reg, i, &remote));

    pthread_t churn;
    testrun(0 == pthread_create(&churn, NULL, stress_churn, &st));

    pthread_t threads[STRESS_WORKERS];
    struct stress_worker workers[STRESS_WORKERS];

    for (int i = 0; i < STRESS_WORKERS; i++) {
        workers[i] = (struct stress_worker){.stress = &st, .id = i};
        testrun(0 == pthread_create(&threads[i], NULL, stress_worker,
                                    &workers[i]));
    }

    for (int i = 0; i < STRESS_WORKERS; i++)
        testrun(0 == pthread_join(threads[i], NULL));

    atomic_store(&st.stop, true);
    testrun(0 == pthread_join(churn, NULL));

    testrun(0 == atomic_load(&st.errors));

    ov_mixer_registry_count count = ov_mixer_registry_count_mixers(st.reg);
    testrun(STRESS_MIXERS == count.mixers);
    testrun(0 == count.used);

    for (int i = 1; i <= STRESS_MIXERS; i++)
        testrun(ov_mixer_registry_unregister_mixer(st.reg, i));

    count = ov_mixer_registry_count_mixers(st.reg);
    testrun(0 == count.mixers);

    testrun(NULL == ov_mixer_registry_free(st.reg));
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
    testrun_test(test_case);
    testrun_test(check_acquire_twice);
    testrun_test(check_user_length);
    testrun_test(check_parameter_and_lock);
    testrun_test(check_concurrent_acquire_release);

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
