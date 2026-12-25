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
        @file           ov_mc_io_buffer_test.c
        @author         Töpfer, Markus

        @date           2026-03-10


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include <time.h>
#include "ov_mc_io_buffer.c"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

struct dummy_userdata {

    ov_mc_io_buffer *self;
    size_t values;
    size_t failures;
    bool drop;
    bool push;
    bool pushed;
    double last;
    char host[OV_HOST_NAME_MAX];
    uint16_t port;
};

/*----------------------------------------------------------------------------*/

static void dummy_success(void *userdata, ov_socket_data remote,
                          ov_value *value) {

    struct dummy_userdata *data = userdata;

    data->values++;
    data->last = ov_value_get_number(ov_value_object_get(value, "a"));
    data->port = remote.port;
    strncpy(data->host, remote.host, OV_HOST_NAME_MAX - 1);

    value = ov_value_free(value);

    if (data->push)
        data->pushed = ov_mc_io_buffer_push(
            data->self, remote,
            (ov_memory_pointer){.start = (uint8_t *)"{\"a\":9}", .length = 7});

    if (data->drop)
        ov_mc_io_buffer_drop(data->self, remote);
}

/*----------------------------------------------------------------------------*/

static void dummy_failure(void *userdata, ov_socket_data remote) {

    UNUSED(remote);
    struct dummy_userdata *data = userdata;
    data->failures++;
}

/*----------------------------------------------------------------------------*/

static bool push(ov_mc_io_buffer *self, ov_socket_data remote,
                 const char *string) {

    return ov_mc_io_buffer_push(
        self, remote,
        (ov_memory_pointer){.start = (uint8_t *)string,
                            .length = strlen(string)});
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_io_buffer_create(void) {

    struct dummy_userdata dummy = {0};

    // a success callback is required
    testrun(NULL == ov_mc_io_buffer_create((ov_mc_io_buffer_config){0}));

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy, .callback.success = dummy_success});

    testrun(self);
    testrun(ov_mc_io_buffer_cast(self));
    testrun(self->dict);

    testrun(NULL == ov_mc_io_buffer_cast(NULL));

    // an object of another type
    uint16_t other = 0x7532;
    testrun(NULL == ov_mc_io_buffer_cast(&other));

    testrun(NULL == ov_mc_io_buffer_free(self));
    testrun(NULL == ov_mc_io_buffer_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_io_buffer_push(void) {

    struct dummy_userdata dummy = {0};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data one = {.host = "127.0.0.1", .port = 1000};
    ov_socket_data two = {.host = "127.0.0.1", .port = 1001};

    testrun(!push(NULL, one, "{}"));
    testrun(!ov_mc_io_buffer_push(self, one, (ov_memory_pointer){0}));
    dummy.failures = 0;

    // a complete value
    testrun(push(self, one, "{\"a\":1}"));
    testrun(1 == dummy.values);
    testrun(1 == dummy.last);
    testrun(1000 == dummy.port);
    testrun(0 == strcmp("127.0.0.1", dummy.host));
    testrun(0 == dummy.failures);

    /* Nothing is kept for a remote whose values are complete: each
     * remote kept a key and an empty buffer. */
    testrun(0 == ov_dict_count(self->dict));

    testrun(push(self, one, "{\"a\":2}\n"));
    testrun(2 == dummy.values);
    testrun(0 == ov_dict_count(self->dict));

    for (uint16_t port = 2000; port < 2100; port++) {

        ov_socket_data remote = {.host = "127.0.0.1", .port = port};
        testrun(push(self, remote, "{\"a\":3}"));
    }

    testrun(102 == dummy.values);
    testrun(0 == dummy.failures);
    testrun(0 == ov_dict_count(self->dict));

    // a value in parts, of two remotes at the same time
    testrun(push(self, one, "{\"a\""));
    testrun(push(self, two, "{\"a\":"));
    testrun(102 == dummy.values);
    testrun(2 == ov_dict_count(self->dict));

    testrun(push(self, two, "5}"));
    testrun(103 == dummy.values);
    testrun(5 == dummy.last);
    testrun(1001 == dummy.port);
    testrun(1 == ov_dict_count(self->dict));

    testrun(push(self, one, ":4} {\"a\":6}{\"a\""));
    testrun(105 == dummy.values);
    testrun(6 == dummy.last);
    testrun(1000 == dummy.port);
    testrun(1 == ov_dict_count(self->dict));

    testrun(ov_mc_io_buffer_drop(self, one));
    testrun(0 == ov_dict_count(self->dict));

    // no JSON
    testrun(0 == dummy.failures);
    testrun(!push(self, one, "x"));
    testrun(1 == dummy.failures);
    testrun(0 == ov_dict_count(self->dict));

    testrun(NULL == ov_mc_io_buffer_free(self));

    // objects only
    dummy = (struct dummy_userdata){0};

    self = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .objects_only = true,
        .callback.userdata = &dummy,
        .callback.success = dummy_success,
        .callback.failure = dummy_failure});

    testrun(self);
    testrun(!push(self, one, "[1]"));
    testrun(1 == dummy.failures);
    testrun(push(self, one, "{\"a\":1}"));
    testrun(1 == dummy.values);

    testrun(NULL == ov_mc_io_buffer_free(self));

    // limit of bytes of an incomplete value
    dummy = (struct dummy_userdata){0};

    self = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .max_bytes = 16,
        .callback.userdata = &dummy,
        .callback.success = dummy_success,
        .callback.failure = dummy_failure});

    testrun(self);
    testrun(push(self, one, "{\"a\":\"0123"));
    testrun(!push(self, one, "0123456789"));
    testrun(1 == dummy.failures);
    testrun(0 == ov_dict_count(self->dict));

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_push_within_callback(void) {

    // refused for the remote of the callback, the rest goes on

    struct dummy_userdata dummy = {.push = true, .pushed = true};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data one = {.host = "127.0.0.1", .port = 1000};

    testrun(push(self, one, "{\"a\":1}{\"a\":2}{\"a\""));
    testrun(!dummy.pushed);
    testrun(2 == dummy.values);
    testrun(2 == dummy.last);
    testrun(0 == dummy.failures);
    testrun(1 == ov_dict_count(self->dict));

    testrun(push(self, one, ":3}"));
    testrun(3 == dummy.values);
    testrun(3 == dummy.last);
    testrun(0 == ov_dict_count(self->dict));

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_drop_within_callback(void) {

    /* The success callback drops the buffer of the remote. The push
     * returns false, the buffer is gone - but the value was delivered:
     * the failure callback was called for it. */

    struct dummy_userdata dummy = {.drop = true};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data one = {.host = "127.0.0.1", .port = 1000};

    testrun(!push(self, one, "{\"a\":1}"));
    testrun(1 == dummy.values);
    testrun(0 == dummy.failures);

    // whatever followed the value is dropped with the buffer
    testrun(!push(self, one, "{\"a\":2}{\"a\":3}"));
    testrun(2 == dummy.values);
    testrun(2 == dummy.last);
    testrun(0 == dummy.failures);
    testrun(0 == ov_dict_count(self->dict));

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_value_in_many_datagrams(void) {

    /* A value arriving byte by byte, with braces and escaped quotes in its
     * strings, is delivered once; the scan state is kept between the
     * datagrams */

    struct dummy_userdata dummy = {0};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data one = {.host = "127.0.0.1", .port = 1000};

    const char *json = "{\"s\":\"}{\\\"]\",\"a\":7,\"t\":[\"{\"]}";
    size_t len = strlen(json);

    for (size_t i = 0; i < len; i++) {

        testrun(ov_mc_io_buffer_push(
            self, one,
            (ov_memory_pointer){.start = (uint8_t *)json + i, .length = 1}));

        if (i + 1 < len) {
            testrun(0 == dummy.values);
            McEntry *entry = ov_dict_get(self->dict, "127.0.0.1:1000");
            testrun(entry);
            const ov_value_json_framer *framer =
                ov_value_json_stream_framer(entry->stream);
            testrun(framer);
            testrun(i + 1 == framer->pos);
        }
    }

    testrun(1 == dummy.values);
    testrun(7 == dummy.last);
    testrun(0 == dummy.failures);

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_large_value_in_small_datagrams(void) {

    /* 8 MiB in datagrams of 1400 bytes: framing the whole buffered value
     * again for each datagram took seconds (quadratic) */

    size_t size = 8u * 1024u * 1024u;
    char *json = malloc(size);
    testrun(json);

    size_t p = 0;
    p += (size_t)sprintf(json, "{\"a\":5,\"pad\":[");
    while (p < size - 300) {
        json[p++] = '"';
        memset(json + p, 'x', 250);
        p += 250;
        json[p++] = '"';
        json[p++] = ',';
    }
    p += (size_t)sprintf(json + p, "1]}");

    struct dummy_userdata dummy = {0};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .max_bytes = size,
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data one = {.host = "127.0.0.1", .port = 1000};

    struct timespec start, stop;
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (size_t o = 0; o < p; o += 1400) {
        size_t n = (p - o < 1400) ? p - o : 1400;
        testrun(ov_mc_io_buffer_push(
            self, one,
            (ov_memory_pointer){.start = (uint8_t *)json + o, .length = n}));
    }

    clock_gettime(CLOCK_MONOTONIC, &stop);
    double seconds = (double)(stop.tv_sec - start.tv_sec) +
                     (double)(stop.tv_nsec - start.tv_nsec) * 1e-9;

    testrun(1 == dummy.values);
    testrun(5 == dummy.last);
    testrun(0 == dummy.failures);

    fprintf(stderr, "8 MiB in 1400 byte datagrams: %.2f s\n", seconds);
    testrun(seconds < 5.0);

    testrun(NULL == ov_mc_io_buffer_free(self));
    free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void drop_and_push_success(void *userdata, ov_socket_data remote,
                                  ov_value *value) {

    struct dummy_userdata *data = userdata;

    data->values++;
    data->last = ov_value_get_number(ov_value_object_get(value, "a"));
    value = ov_value_free(value);

    /* drop the remote and start a new value for it: the new entry may get
     * the address of the old one */
    if (1 == data->values) {
        ov_mc_io_buffer_drop(data->self, remote);
        push(data->self, remote, "{\"a\":9");
    }
}

int check_drop_and_push_within_callback(void) {

    struct dummy_userdata dummy = {0};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = drop_and_push_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data one = {.host = "127.0.0.1", .port = 1000};

    // the rest of the dropped buffer is not parsed
    testrun(!push(self, one, "{\"a\":1}{\"a\":2}"));
    testrun(1 == dummy.values);
    testrun(1 == ov_dict_count(self->dict));

    // the value started in the callback is completed
    testrun(push(self, one, "}"));
    testrun(2 == dummy.values);
    testrun(9 == dummy.last);
    testrun(0 == dummy.failures);

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_max_entries_lru_eviction(void) {

    struct dummy_userdata dummy = {0};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .max_entries = 3,
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data s1 = {.host = "10.0.0.1", .port = 1001};
    ov_socket_data s2 = {.host = "10.0.0.1", .port = 1002};
    ov_socket_data s3 = {.host = "10.0.0.1", .port = 1003};
    ov_socket_data s4 = {.host = "10.0.0.1", .port = 1004};

    /* Three incomplete senders fill the cache */
    testrun(push(self, s1, "{\"a\":"));
    testrun(push(self, s2, "{\"a\":"));
    testrun(push(self, s3, "{\"a\":"));
    testrun(3 == ov_dict_count(self->dict));
    testrun(3 == self->entry_count);

    /* Touch s1 so s2 becomes the LRU victim */
    testrun(push(self, s1, " "));

    /* Pushing a 4th sender must evict s2 and cap entry_count at 3 */
    testrun(push(self, s4, "{\"a\":"));
    testrun(3 == ov_dict_count(self->dict));
    testrun(3 == self->entry_count);
    testrun(NULL != ov_dict_get(self->dict, "10.0.0.1:1001"));
    testrun(NULL == ov_dict_get(self->dict, "10.0.0.1:1002"));
    testrun(NULL != ov_dict_get(self->dict, "10.0.0.1:1003"));
    testrun(NULL != ov_dict_get(self->dict, "10.0.0.1:1004"));

    /* Completing s1 still delivers its value */
    testrun(push(self, s1, "42}"));
    testrun(1 == dummy.values);
    testrun(42 == dummy.last);
    testrun(2 == self->entry_count);

    testrun(NULL == ov_mc_io_buffer_free(self));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The keys of the entries from the one used last to the one used first. */
static bool lru_order_is(ov_mc_io_buffer *self, const char *expect) {

    char order[1024] = {0};
    size_t forward = 0;
    size_t backward = 0;

    for (McEntry *e = self->lru_head; e; e = e->lru_next) {

        // "10.0.0.1:1001" is "1"
        strncat(order, e->key + strlen(e->key) - 1, 1);
        forward++;

        if (e->lru_next && (e->lru_next->lru_prev != e))
            return false;

        if (!e->lru_next && (self->lru_tail != e))
            return false;
    }

    for (McEntry *e = self->lru_tail; e; e = e->lru_prev)
        backward++;

    if (self->lru_head && self->lru_head->lru_prev)
        return false;

    if (!self->lru_head && self->lru_tail)
        return false;

    return (forward == backward) && (0 == strcmp(order, expect));
}

/*----------------------------------------------------------------------------*/

static int check_lru_order(void) {

    struct dummy_userdata dummy = {0};

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    ov_socket_data s1 = {.host = "10.0.0.1", .port = 1001};
    ov_socket_data s2 = {.host = "10.0.0.1", .port = 1002};
    ov_socket_data s3 = {.host = "10.0.0.1", .port = 1003};
    ov_socket_data s4 = {.host = "10.0.0.1", .port = 1004};

    testrun(lru_order_is(self, ""));

    testrun(push(self, s1, "{\"a\":"));
    testrun(lru_order_is(self, "1"));

    // the only entry is used again
    testrun(push(self, s1, " "));
    testrun(lru_order_is(self, "1"));

    testrun(push(self, s2, "{\"a\":"));
    testrun(push(self, s3, "{\"a\":"));
    testrun(push(self, s4, "{\"a\":"));
    testrun(lru_order_is(self, "4321"));
    testrun(4 == self->entry_count);

    // the head is used: nothing moves
    testrun(push(self, s4, " "));
    testrun(lru_order_is(self, "4321"));

    // one of the middle
    testrun(push(self, s2, " "));
    testrun(lru_order_is(self, "2431"));

    // the tail
    testrun(push(self, s1, " "));
    testrun(lru_order_is(self, "1243"));

    McEntry *e1 = ov_dict_get(self->dict, "10.0.0.1:1001");
    McEntry *e2 = ov_dict_get(self->dict, "10.0.0.1:1002");
    McEntry *e3 = ov_dict_get(self->dict, "10.0.0.1:1003");
    McEntry *e4 = ov_dict_get(self->dict, "10.0.0.1:1004");

    testrun(e1 && e2 && e3 && e4);
    testrun(self->lru_head == e1);
    testrun(self->lru_tail == e3);

    // nothing to do without buffer or entry
    lru_unlink(NULL, e2);
    lru_unlink(self, NULL);
    lru_push_front(NULL, e2);
    lru_push_front(self, NULL);
    lru_touch(NULL, e2);
    lru_touch(self, NULL);
    testrun(lru_order_is(self, "1243"));
    testrun(NULL == mc_entry_free(NULL));

    // taken out and put in front by hand
    lru_unlink(self, e2);
    testrun(lru_order_is(self, "143"));
    testrun(NULL == e2->lru_prev);
    testrun(NULL == e2->lru_next);

    // an entry which is not linked is not the head or tail: nothing changes
    lru_unlink(self, e2);
    testrun(lru_order_is(self, "143"));

    lru_push_front(self, e2);
    testrun(lru_order_is(self, "2143"));

    lru_touch(self, e3);
    testrun(lru_order_is(self, "3214"));
    testrun(self->lru_tail == e4);

    /* Entries removed: a remote dropped in the middle, at the tail and
     * at the head, completed values, and a failure. */

    testrun(ov_mc_io_buffer_drop(self, s2));
    testrun(lru_order_is(self, "314"));
    testrun(3 == self->entry_count);
    testrun(3 == ov_dict_count(self->dict));

    testrun(ov_mc_io_buffer_drop(self, s4));
    testrun(lru_order_is(self, "31"));
    testrun(2 == self->entry_count);

    // completed: the head is removed
    testrun(push(self, s3, "7}"));
    testrun(1 == dummy.values);
    testrun(7 == dummy.last);
    testrun(1003 == dummy.port);
    testrun(lru_order_is(self, "1"));
    testrun(1 == self->entry_count);

    // no JSON: the last entry is removed
    testrun(0 == dummy.failures);
    testrun(!push(self, s1, "x}"));
    testrun(1 == dummy.failures);
    testrun(1 == dummy.values);
    testrun(lru_order_is(self, ""));
    testrun(0 == self->entry_count);
    testrun(0 == ov_dict_count(self->dict));
    testrun(NULL == self->lru_head);
    testrun(NULL == self->lru_tail);

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_push_arguments_and_modes(void) {

    struct dummy_userdata dummy = {0};
    ov_socket_data remote = {.host = "10.0.0.1", .port = 1001};
    ov_socket_data other = {.host = "10.0.0.2", .port = 1001};

    // no buffer
    testrun(!push(NULL, remote, "{\"a\":1}"));
    testrun(!ov_mc_io_buffer_drop(NULL, remote));

    /* Without failure callback, with debug. */

    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .debug = true,
            .callback.userdata = &dummy,
            .callback.success = dummy_success});

    testrun(self);
    dummy.self = self;

    testrun(!ov_mc_io_buffer_push(self, remote, (ov_memory_pointer){0}));
    testrun(!ov_mc_io_buffer_push(
        self, remote,
        (ov_memory_pointer){.start = (uint8_t *)"{}", .length = 0}));
    testrun(!ov_mc_io_buffer_push(
        self, remote, (ov_memory_pointer){.start = NULL, .length = 2}));
    testrun(0 == ov_dict_count(self->dict));
    testrun(0 == dummy.values);
    testrun(0 == dummy.failures);

    testrun(!push(self, remote, "}"));
    testrun(0 == dummy.values);
    testrun(0 == dummy.failures);
    testrun(0 == ov_dict_count(self->dict));
    testrun(0 == self->entry_count);

    // any value is one
    testrun(push(self, remote, "[1,2]"));
    testrun(1 == dummy.values);
    testrun(push(self, remote, "{\"a\":3}"));
    testrun(2 == dummy.values);
    testrun(3 == dummy.last);
    testrun(0 == strcmp("10.0.0.1", dummy.host));
    testrun(1001 == dummy.port);

    testrun(NULL == ov_mc_io_buffer_free(self));

    /* Objects only, with failure callback. */

    memset(&dummy, 0, sizeof(dummy));

    self = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .objects_only = true,
        .callback.userdata = &dummy,
        .callback.success = dummy_success,
        .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    // arguments which are none are failures as well
    testrun(!ov_mc_io_buffer_push(self, remote, (ov_memory_pointer){0}));
    testrun(1 == dummy.failures);

    testrun(!push(self, remote, "[1,2]"));
    testrun(2 == dummy.failures);
    testrun(0 == dummy.values);
    testrun(0 == ov_dict_count(self->dict));

    testrun(push(self, remote, "{\"a\":4}"));
    testrun(1 == dummy.values);
    testrun(4 == dummy.last);
    testrun(2 == dummy.failures);

    /* The same port at another host is another remote: the failure of
     * one leaves what the other one sent so far. */

    testrun(push(self, remote, "{\"a\":"));
    testrun(push(self, other, "{\"a\":"));
    testrun(2 == ov_dict_count(self->dict));
    testrun(2 == self->entry_count);

    testrun(!push(self, other, "}"));
    testrun(3 == dummy.failures);
    testrun(1 == ov_dict_count(self->dict));
    testrun(1 == self->entry_count);
    testrun(NULL != ov_dict_get(self->dict, "10.0.0.1:1001"));

    testrun(push(self, remote, "5}"));
    testrun(2 == dummy.values);
    testrun(5 == dummy.last);
    testrun(0 == strcmp("10.0.0.1", dummy.host));
    testrun(0 == ov_dict_count(self->dict));

    // two values in one datagram, and the start of a third
    testrun(push(self, other, "{\"a\":6}{\"a\":7}{\"a\""));
    testrun(4 == dummy.values);
    testrun(7 == dummy.last);
    testrun(0 == strcmp("10.0.0.2", dummy.host));
    testrun(1 == ov_dict_count(self->dict));

    testrun(push(self, other, ":8}"));
    testrun(5 == dummy.values);
    testrun(8 == dummy.last);
    testrun(0 == ov_dict_count(self->dict));
    testrun(3 == dummy.failures);

    testrun(NULL == ov_mc_io_buffer_free(self));

    /* More than max_bytes without a value is a failure. */

    memset(&dummy, 0, sizeof(dummy));

    self = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .max_bytes = 16,
        .max_entries = 1,
        .callback.userdata = &dummy,
        .callback.success = dummy_success,
        .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    testrun(push(self, remote, "{\"a\":"));
    testrun(1 == self->entry_count);

    // one entry only: the other remote takes the place
    testrun(push(self, other, "{\"a\":"));
    testrun(1 == self->entry_count);
    testrun(1 == ov_dict_count(self->dict));
    testrun(NULL == ov_dict_get(self->dict, "10.0.0.1:1001"));
    testrun(NULL != ov_dict_get(self->dict, "10.0.0.2:1001"));

    testrun(!push(self, other, "                     "));
    testrun(1 == dummy.failures);
    testrun(0 == dummy.values);
    testrun(0 == self->entry_count);
    testrun(0 == ov_dict_count(self->dict));

    testrun(NULL == ov_mc_io_buffer_free(self));

    // the default limit of a value which does not end
    memset(&dummy, 0, sizeof(dummy));

    self = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .callback.userdata = &dummy,
        .callback.success = dummy_success,
        .callback.failure = dummy_failure});

    testrun(self);
    dummy.self = self;

    static uint8_t datagram[32 * 1024];
    memset(datagram, 'x', sizeof(datagram));

    const ov_memory_pointer content = {.start = datagram,
                                       .length = sizeof(datagram)};

    testrun(push(self, remote, "[\""));

    for (size_t sent = sizeof(datagram); sent < 1024 * 1024;
         sent += sizeof(datagram))
        testrun(ov_mc_io_buffer_push(self, remote, content));

    testrun(!ov_mc_io_buffer_push(self, remote, content));
    testrun(1 == dummy.failures);
    testrun(0 == self->entry_count);

    testrun(NULL == ov_mc_io_buffer_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void free_self_on_failure(void *userdata, ov_socket_data remote) {

    UNUSED(remote);
    struct dummy_userdata *data = userdata;
    data->failures++;
    data->self = ov_mc_io_buffer_free(data->self);
}

static int check_failure_callback_frees_buffer(void) {

    struct dummy_userdata dummy = {0};
    ov_socket_data remote = {.host = "10.0.0.1", .port = 1001};

    /* Case 1: failure on buffered partial JSON frees self inside callback */
    ov_mc_io_buffer *self =
        ov_mc_io_buffer_create((ov_mc_io_buffer_config){
            .callback.userdata = &dummy,
            .callback.success = dummy_success,
            .callback.failure = free_self_on_failure});
    testrun(self);
    dummy.self = self;

    testrun(push(self, remote, "{\"a\":"));
    testrun(!push(self, remote, "not-json}"));
    testrun(1 == dummy.failures);
    testrun(NULL == dummy.self);

    /* Case 2: failure on invalid empty input frees self inside callback */
    dummy = (struct dummy_userdata){0};
    self = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .callback.userdata = &dummy,
        .callback.success = dummy_success,
        .callback.failure = free_self_on_failure});
    testrun(self);
    dummy.self = self;

    testrun(!ov_mc_io_buffer_push(self, remote, (ov_memory_pointer){0}));
    testrun(1 == dummy.failures);
    testrun(NULL == dummy.self);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

        testrun_init();
        testrun_test(test_ov_mc_io_buffer_create);
        testrun_test(test_ov_mc_io_buffer_push);
        testrun_test(check_drop_within_callback);
    testrun_test(check_push_within_callback);
        testrun_test(check_value_in_many_datagrams);
        testrun_test(check_large_value_in_small_datagrams);
        testrun_test(check_drop_and_push_within_callback);
        testrun_test(check_max_entries_lru_eviction);
        testrun_test(check_lru_order);
        testrun_test(check_push_arguments_and_modes);
        testrun_test(check_failure_callback_frees_buffer);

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
