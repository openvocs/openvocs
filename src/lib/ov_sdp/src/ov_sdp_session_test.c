/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sdp_session_test.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        ------------------------------------------------------------------------
*/
/* What ov_sdp_string_free_wiped frees: each byte of it MUST be 0 */
#include <stdbool.h>
#include <stdlib.h>
static size_t wiped_frees = 0;
static size_t wiped_nonzero = 0;
static void wiped_free(char *string, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (0 != string[i])
            wiped_nonzero++;
    }
    wiped_frees++;
    free(string);
}
#define OV_SDP_STRING_FREE(string, size) wiped_free((string), (size))

/* The parser which reads a persisted session back: it may be made to
 * fail after it parsed (a value which is written but refused) */
#include <stdbool.h>
#include <stddef.h>
struct ov_sdp_session;
static bool fake_parse_session(const char *string, size_t length,
                               struct ov_sdp_session *session);
#define IMPL_PARSE_SESSION fake_parse_session

#include "ov_sdp_session.c"
#include <ov_test/testrun.h>

static bool fake_parse_fails = false;

/* sessions handed to the parser which had a buffer: the parser clears
 * the session and creates one of its own, that one was for nothing */
static size_t fake_parse_buffers = 0;

static bool fake_parse_session(const char *string, size_t length,
                               struct ov_sdp_session *session) {

    DefaultSession *d = AS_DEFAULT_SESSION(session);
    if (d && d->buffer)
        fake_parse_buffers++;

    bool ok = ov_sdp_parse_session(string, length, session);
    return ok && !fake_parse_fails;
}
#include "../include/ov_sdp_attribute.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int test_ov_sdp_session_create(void) {

    ov_sdp_session *session = NULL;
    ov_sdp_session *session0 = NULL;
    ov_sdp_session *session1 = NULL;
    ov_sdp_session *session2 = NULL;
    ov_sdp_session *session3 = NULL;
    DefaultSession *sess = NULL;

    session0 = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session0);

    testrun(sess);
    testrun(sess->buffer);

    /*
     *      Check session structure
     */

    session = session0;

    testrun(0 == session->version);
    testrun(NULL == session->name);

    testrun(NULL == session->origin.name);
    testrun(0 == session->origin.id);
    testrun(0 == session->origin.version);
    testrun(NULL == session->origin.connection.nettype);
    testrun(NULL == session->origin.name);

    testrun(NULL == session->time);

    testrun(NULL == session->info);
    testrun(NULL == session->uri);
    testrun(NULL == session->key);

    testrun(NULL == session->connection);
    testrun(NULL == session->email);
    testrun(NULL == session->phone);

    testrun(NULL == session->bandwidth);
    testrun(NULL == session->attributes);
    testrun(NULL == session->description);

    testrun(NULL == ov_sdp_session_free(session));

    /*
     *      Create session with (empty cache)
     */

    session = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session);
    testrun(sess);
    testrun(sess->buffer);
    session0 = session;

    session1 = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session1);
    testrun(sess);
    testrun(sess->buffer);

    session2 = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session2);
    testrun(sess);
    testrun(sess->buffer);

    session3 = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session3);
    testrun(sess);
    testrun(sess->buffer);

    ov_sdp_enable_caching(50);

    /*
     *      Recache some sessions
     *
     *      @NOTE this test is build around LIFO cache
     *
     */

    testrun(NULL == ov_sdp_session_free(session0));
    testrun(NULL == ov_sdp_session_free(session1));
    testrun(NULL == ov_sdp_session_free(session2));
    testrun(NULL == ov_sdp_session_free(session3));

    session = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session);
    testrun(session == session3);
    testrun(sess);
    testrun(sess->buffer);

    session = ov_sdp_session_create();
    testrun(session);
    testrun(session == session2);

    session = ov_sdp_session_create();
    testrun(session);
    testrun(session == session1);

    session = ov_sdp_session_create();
    testrun(session);
    testrun(session == session0);

    session = ov_sdp_session_create();
    testrun(session);

    testrun(NULL == ov_sdp_session_free(session));
    testrun(NULL == ov_sdp_session_free(session0));
    testrun(NULL == ov_sdp_session_free(session1));
    testrun(NULL == ov_sdp_session_free(session2));
    testrun(NULL == ov_sdp_session_free(session3));

    ov_sdp_disable_caching();

    session = ov_sdp_session_create();
    sess = AS_DEFAULT_SESSION(session);
    /*
     *  On mocOS the pointer of session0 is reassigned. TBD debug?
     */
    // testrun(session != session3);
    // testrun(session != session2);
    // testrun(session != session1);
    // testrun(session != session0);

    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}

int test_ov_sdp_enable_caching(void) {

    ov_sdp_session *s1[10] = {0};
    ov_sdp_session *s2[10] = {0};

    for (size_t i = 0; i < 10; i++)
        s1[i] = ov_sdp_session_create();

    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    ov_sdp_enable_caching(5);

    testrun(NULL != ov_sdp_cache.session);
    testrun(NULL != ov_sdp_cache.buffer);
    testrun(NULL != ov_sdp_cache.description);
    testrun(NULL != ov_sdp_cache.bandwidth);
    testrun(NULL != ov_sdp_cache.list);
    testrun(NULL != ov_sdp_cache.time);
    testrun(NULL != ov_sdp_cache.connection);

    for (size_t i = 0; i < 10; i++)
        ov_sdp_session_free(s1[i]);

    for (size_t i = 0; i < 10; i++)
        s2[i] = ov_sdp_session_create();

    /*
     *  Check pop first (stack)
     */

    testrun(s2[0] == s1[4]);
    testrun(s2[1] == s1[3]);
    testrun(s2[2] == s1[2]);
    testrun(s2[3] == s1[1]);
    testrun(s2[4] == s1[0]);

    ov_sdp_disable_caching();

    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    for (size_t i = 0; i < 10; i++)
        s2[i] = ov_sdp_session_free(s2[i]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_disable_caching(void) {

    ov_sdp_session *sess[10] = {0};
    ov_buffer *buff[10] = {0};
    ov_dict *band[10] = {0};
    ov_sdp_list *list[10] = {0};
    ov_sdp_connection *conn[10] = {0};
    ov_sdp_time *time[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    ov_sdp_enable_caching(10);

    for (size_t i = 0; i < 10; i++) {
        sess[i] = ov_sdp_session_create();
        buff[i] = ov_buffer_create(100);
        band[i] = ov_sdp_bandwidth_create();
        list[i] = ov_sdp_list_create();
        conn[i] = ov_sdp_connection_create();
        time[i] = ov_sdp_time_create();
    }

    for (size_t i = 0; i < 10; i++) {
        sess[i] = ov_sdp_session_free(sess[i]);
        buff[i] = ov_sdp_buffer_free(buff[i]);
        band[i] = ov_sdp_bandwidth_free(band[i]);
        list[i] = ov_sdp_list_free(list[i]);
        conn[i] = ov_sdp_connection_free(conn[i]);
        time[i] = ov_sdp_time_free(time[i]);
    }

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_buffer_create(void) {

    ov_buffer *b1[10] = {0};
    ov_buffer *b2[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_buffer_create();

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_buffer_free(b1[i]);

    ov_sdp_enable_caching(10);

    testrun(true == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_buffer_create();

    for (size_t i = 0; i < 10; i++) {
        ov_sdp_buffer_free(b1[i]);
        b2[i] = ov_sdp_buffer_create();
        testrun(b1[i] == b2[i]);
    }

    for (size_t i = 0; i < 10; i++)
        b2[i] = ov_sdp_buffer_free(b2[i]);

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_buffer_free(void) {

    // tested @see test_ov_sdp_buffer_create
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_description_create(void) {

    ov_sdp_description *b1[10] = {0};
    ov_sdp_description *b2[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_description_create();

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_description_free(b1[i]);

    ov_sdp_enable_caching(10);

    testrun(true == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_description_create();

    for (size_t i = 0; i < 10; i++) {
        ov_sdp_description_free(b1[i]);
        b2[i] = ov_sdp_description_create();
        testrun(b1[i] == b2[i]);
    }

    for (size_t i = 0; i < 10; i++)
        b2[i] = ov_sdp_description_free(b2[i]);

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_description_free(void) {

    // tested @see test_ov_sdp_description_create
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_bandwidth_create(void) {

    ov_dict *b1[10] = {0};
    ov_dict *b2[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_bandwidth_create();

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_bandwidth_free(b1[i]);

    ov_sdp_enable_caching(10);

    testrun(true == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_bandwidth_create();

    for (size_t i = 0; i < 10; i++) {
        ov_sdp_bandwidth_free(b1[i]);
        b2[i] = ov_sdp_bandwidth_create();
        testrun(b1[i] == b2[i]);
    }

    for (size_t i = 0; i < 10; i++)
        b2[i] = ov_sdp_bandwidth_free(b2[i]);

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_bandwidth_free(void) {

    // tested @see test_ov_sdp_bandwidth_create
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_list_create(void) {

    ov_sdp_list *b1[10] = {0};
    ov_sdp_list *b2[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_list_create();

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_list_free(b1[i]);

    ov_sdp_enable_caching(10);

    testrun(true == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_list_create();

    for (size_t i = 0; i < 10; i++) {
        ov_sdp_list_free(b1[i]);
        b2[i] = ov_sdp_list_create();
        testrun(b1[i] == b2[i]);
    }

    for (size_t i = 0; i < 10; i++)
        b2[i] = ov_sdp_list_free(b2[i]);

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_list_free(void) {

    // tested @see ov_sdp_list_create
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_time_create(void) {

    ov_sdp_time *b1[10] = {0};
    ov_sdp_time *b2[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_time_create();

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_time_free(b1[i]);

    ov_sdp_enable_caching(10);

    testrun(true == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_time_create();

    for (size_t i = 0; i < 10; i++) {
        ov_sdp_time_free(b1[i]);
        b2[i] = ov_sdp_time_create();
        testrun(b1[i] == b2[i]);
    }

    for (size_t i = 0; i < 10; i++)
        b2[i] = ov_sdp_time_free(b2[i]);

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_time_free(void) {

    // tested @see test_ov_sdp_time_create
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_connection_create(void) {

    ov_sdp_connection *b1[10] = {0};
    ov_sdp_connection *b2[10] = {0};

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_connection_create();

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_connection_free(b1[i]);

    ov_sdp_enable_caching(10);

    testrun(true == ov_sdp_cache.enabled);

    for (size_t i = 0; i < 10; i++)
        b1[i] = ov_sdp_connection_create();

    for (size_t i = 0; i < 10; i++) {
        ov_sdp_connection_free(b1[i]);
        b2[i] = ov_sdp_connection_create();
        testrun(b1[i] == b2[i]);
    }

    for (size_t i = 0; i < 10; i++)
        b2[i] = ov_sdp_connection_free(b2[i]);

    ov_sdp_disable_caching();

    testrun(false == ov_sdp_cache.enabled);
    testrun(NULL == ov_sdp_cache.session);
    testrun(NULL == ov_sdp_cache.buffer);
    testrun(NULL == ov_sdp_cache.description);
    testrun(NULL == ov_sdp_cache.bandwidth);
    testrun(NULL == ov_sdp_cache.list);
    testrun(NULL == ov_sdp_cache.time);
    testrun(NULL == ov_sdp_cache.connection);

    /*
     *  Check valgrind run
     */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_connection_free(void) {

    // tested @see test_ov_sdp_connection_create
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_session_cast(void) {

    for (size_t i = 0; i < 0xffff; i++) {

        ov_sdp_session session = (ov_sdp_session){.magic_byte = i};

        if (i == OV_SDP_SESSION_MAGIC_BYTE) {
            testrun(ov_sdp_session_cast(&session));
        } else {
            testrun(!ov_sdp_session_cast(&session));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_session_clear(void) {

    ov_dict *dict = ov_sdp_bandwidth_create();
    ov_sdp_session *session = ov_sdp_session_create();
    testrun(session);

    testrun(!ov_sdp_session_clear(NULL));
    testrun(!ov_sdp_session_clear((ov_sdp_session *)dict));

    testrun(ov_sdp_session_clear(session));

    testrun(0 == session->version);
    testrun(NULL == session->name);
    testrun(NULL == session->origin.name);
    testrun(0 == session->origin.id);
    testrun(0 == session->origin.version);
    testrun(NULL == session->origin.connection.nettype);
    testrun(NULL == session->origin.connection.addrtype);
    testrun(NULL == session->origin.connection.address);

    testrun(NULL == session->info);
    testrun(NULL == session->uri);
    testrun(NULL == session->key);

    testrun(NULL == session->connection);
    testrun(NULL == session->email);
    testrun(NULL == session->phone);
    testrun(NULL == session->bandwidth);
    testrun(NULL == session->attributes);
    testrun(NULL == session->description);

    session->version = 10;
    session->name = "name";
    session->origin.name = "origin";
    session->origin.id = 100;
    session->origin.version = 1;
    session->origin.connection.nettype = "IN";
    session->origin.connection.addrtype = "IP4";
    session->origin.connection.address = "127.0.0.1";
    session->info = "info";
    session->uri = "uri";
    session->key = "plain";
    session->connection = ov_sdp_connection_create();
    session->email = ov_sdp_list_create();
    session->phone = ov_sdp_list_create();
    session->bandwidth = ov_sdp_bandwidth_create();
    session->attributes = ov_sdp_list_create();
    session->description = ov_sdp_description_create();

    testrun(ov_sdp_session_clear(session));

    testrun(0 == session->version);
    testrun(NULL == session->name);
    testrun(NULL == session->origin.name);
    testrun(0 == session->origin.id);
    testrun(0 == session->origin.version);
    testrun(NULL == session->origin.connection.nettype);
    testrun(NULL == session->origin.connection.addrtype);
    testrun(NULL == session->origin.connection.address);

    testrun(NULL == session->info);
    testrun(NULL == session->uri);
    testrun(NULL == session->key);

    testrun(NULL == session->connection);
    testrun(NULL == session->email);
    testrun(NULL == session->phone);
    testrun(NULL == session->bandwidth);
    testrun(NULL == session->attributes);
    testrun(NULL == session->description);

    DefaultSession *sess = AS_DEFAULT_SESSION(session);
    testrun(NULL == sess->buffer);

    session = ov_sdp_session_free(session);
    dict = ov_sdp_bandwidth_free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_session_free(void) {

    ov_dict *dict = ov_sdp_bandwidth_create();
    ov_sdp_session *session = ov_sdp_session_create();
    testrun(session);

    testrun(NULL == ov_sdp_session_free(NULL));
    testrun(dict == ov_sdp_session_free(dict));

    testrun(NULL == ov_sdp_session_free(session));

    session = ov_sdp_session_create();
    session->version = 10;
    session->name = "name";
    session->origin.name = "origin";
    session->origin.id = 100;
    session->origin.version = 1;
    session->origin.connection.nettype = "IN";
    session->origin.connection.addrtype = "IP4";
    session->origin.connection.address = "127.0.0.1";
    session->info = "info";
    session->uri = "uri";
    session->key = "plain";
    session->connection = ov_sdp_connection_create();
    session->email = ov_sdp_list_create();
    session->phone = ov_sdp_list_create();
    session->bandwidth = ov_sdp_bandwidth_create();
    session->attributes = ov_sdp_list_create();
    session->description = ov_sdp_description_create();

    testrun(NULL == ov_sdp_session_free(session));

    session = ov_sdp_session_create();

    /*
     *      Set min required
     */

    session->name = "name";

    session->origin.name = "-";
    session->origin.id = 0;
    session->origin.version = 0;

    session->origin.connection.nettype = "net";
    session->origin.connection.addrtype = "type";
    session->origin.connection.address = "addr";

    session->time = ov_sdp_time_create();

    testrun(ov_sdp_session_persist(session));

    session->version = 0;
    session->name = "-";
    session->origin.name = "origin";
    session->origin.id = 100;
    session->origin.version = 1;
    session->origin.connection.nettype = "IN";
    session->origin.connection.addrtype = "IP4";
    session->origin.connection.address = "127.0.0.1";
    session->info = "info";
    session->uri = "uri";
    session->key = "clear:text";
    session->connection = ov_sdp_connection_create();
    session->connection->nettype = "IN";
    session->connection->addrtype = "IP6";
    session->connection->address = "::1";
    session->attributes = ov_sdp_list_create();
    session->attributes->key = "1";
    session->attributes->value = "2";
    session->description = ov_sdp_description_create();
    session->description->media.name = "audio";
    session->description->media.protocol = "RTP/AVP";
    session->description->media.port = 1234;
    session->description->media.formats = ov_sdp_list_create();
    session->description->media.formats->value = "100";
    testrun(ov_sdp_session_persist(session));

    testrun(NULL == ov_sdp_session_free(session));
    dict = ov_sdp_bandwidth_free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_session_persist(void) {

    ov_dict *dict = ov_sdp_bandwidth_create();
    ov_sdp_session *session = ov_sdp_session_create();
    testrun(session);

    testrun(!ov_sdp_session_persist(NULL));
    testrun(!ov_sdp_session_persist((ov_sdp_session *)dict));

    // invalid session
    testrun(!ov_sdp_session_persist(session));

    session->version = 0;
    session->name = "name";
    session->time = ov_sdp_time_create();
    session->origin.name = "origin";
    session->origin.id = 100;
    session->origin.version = 1;
    session->origin.connection.nettype = "IN";
    session->origin.connection.addrtype = "IP4";
    session->origin.connection.address = "127.0.0.1";
    session->info = "info";
    session->uri = "uri";
    session->key = "clear:text";
    session->connection = ov_sdp_connection_create();
    session->connection->nettype = "IN";
    session->connection->addrtype = "IP6";
    session->connection->address = "::";
    session->attributes = ov_sdp_list_create();
    session->attributes->key = "1";
    session->attributes->value = "2";
    session->description = ov_sdp_description_create();
    session->description->media.name = "audio";
    session->description->media.protocol = "RTP/AVP";
    session->description->media.port = 1234;
    session->description->media.formats = ov_sdp_list_create();
    session->description->media.formats->value = "100";

    // the session read back is created without a buffer of its own
    fake_parse_buffers = 0;
    testrun(ov_sdp_session_persist(session));
    testrun(0 == fake_parse_buffers);

    /*
     *  We check persisance over the implementation
     *  (content written to internal buffer)
     */

    DefaultSession *sess = AS_DEFAULT_SESSION(session);

    size_t offset = session->name - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "name", 4));

    offset = session->origin.connection.address - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "127.0.0.1", 9));

    offset = session->info - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "info", 4));

    offset = session->key - (char *)sess->buffer->start;
    testrun(0 ==
            strncmp((char *)sess->buffer->start + offset, "clear:text", 10));

    offset = session->uri - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "uri", 3));

    offset = session->connection->address - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "::", 2));

    offset = session->description->media.name - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "audio", 5));

    offset = session->description->media.protocol - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "RTP/AVP", 7));

    /* A version other than 0 is no SDP (RFC 8866 5.1) and is refused
     * before anything is written: the session is invalid and stays as
     * it is. ("v=1" was written, refused by the parser, and the session
     * was left empty.) */

    session->version = 1;
    session->name = "changed";

    testrun(!ov_sdp_session_persist(session));

    testrun(1 == session->version);
    testrun(session->name);
    testrun(0 == strcmp(session->name, "changed"));
    testrun(session->origin.name);
    testrun(0 == strcmp(session->origin.name, "origin"));
    testrun(100 == session->origin.id);
    testrun(session->time);
    testrun(session->connection);
    testrun(0 == strcmp(session->connection->address, "::"));
    testrun(session->attributes);
    testrun(session->description);
    testrun(0 == strcmp(session->description->media.name, "audio"));
    testrun(1234 == session->description->media.port);

    // ... and is persisted once it is valid again
    session->version = 0;
    testrun(ov_sdp_session_persist(session));
    testrun(0 == strcmp(session->name, "changed"));
    testrun(0 == strcmp(session->description->media.name, "audio"));

    sess = AS_DEFAULT_SESSION(session);
    testrun(session->name >= (char *)sess->buffer->start);
    testrun(session->name <
            (char *)sess->buffer->start + sess->buffer->length);

    /* Written, but not read back: the session was left empty (its content
     * lost). It is unchanged now, as for a session which cannot be
     * written. */

    char name[] = "volatile";
    session->name = name;
    ov_sdp_description *description = session->description;
    ov_buffer *buffer = sess->buffer;

    fake_parse_fails = true;
    testrun(!ov_sdp_session_persist(session));
    fake_parse_fails = false;

    testrun(session->name == name);
    testrun(0 == session->version);
    testrun(session->origin.name);
    testrun(0 == strcmp(session->origin.name, "origin"));
    testrun(100 == session->origin.id);
    testrun(session->description == description);
    testrun(0 == strcmp(session->description->media.name, "audio"));
    testrun(1234 == session->description->media.port);
    testrun(session->connection);
    testrun(0 == strcmp(session->connection->address, "::"));
    testrun(AS_DEFAULT_SESSION(session)->buffer == buffer);

    // ... and persisted when it can be read back
    testrun(ov_sdp_session_persist(session));
    testrun(session->name != name);
    testrun(0 == strcmp(session->name, "volatile"));
    memset(name, 0, sizeof(name));
    testrun(0 == strcmp(session->name, "volatile"));
    testrun(0 == strcmp(session->description->media.name, "audio"));

    testrun(NULL == ov_sdp_session_free(session));
    dict = ov_sdp_bandwidth_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_session_copy(void) {

    ov_dict *dict = ov_sdp_bandwidth_create();
    ov_sdp_session *session = NULL;
    ov_sdp_session *copy = NULL;

    session = ov_sdp_session_create();
    testrun(session);

    testrun(NULL == ov_sdp_session_copy(NULL));
    testrun(NULL == ov_sdp_session_copy((ov_sdp_session *)dict));

    // copy empty (invalid)
    testrun(NULL == ov_sdp_session_copy(session));

    // copy valid
    session->version = 0;
    session->name = "name";
    session->time = ov_sdp_time_create();
    session->origin.name = "origin";
    session->origin.id = 100;
    session->origin.version = 1;
    session->origin.connection.nettype = "IN";
    session->origin.connection.addrtype = "IP4";
    session->origin.connection.address = "127.0.0.1";
    session->info = "info";
    session->uri = "uri";
    session->key = "clear:text";
    session->connection = ov_sdp_connection_create();
    session->connection->nettype = "IN";
    session->connection->addrtype = "IP6";
    session->connection->address = "::";
    session->attributes = ov_sdp_list_create();
    session->attributes->key = "1";
    session->attributes->value = "2";
    session->description = ov_sdp_description_create();
    session->description->media.name = "audio";
    session->description->media.protocol = "RTP/AVP";
    session->description->media.port = 1234;
    session->description->media.formats = ov_sdp_list_create();
    session->description->media.formats->value = "100";

    copy = ov_sdp_session_copy(session);
    testrun(copy);

    /*
     *  We check persisance over the implementation
     *  (content written to internal buffer)
     */

    DefaultSession *sess = AS_DEFAULT_SESSION(copy);

    size_t offset = copy->name - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "name", 4));

    offset = copy->origin.connection.address - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "127.0.0.1", 9));

    offset = copy->info - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "info", 4));

    offset = copy->key - (char *)sess->buffer->start;
    testrun(0 ==
            strncmp((char *)sess->buffer->start + offset, "clear:text", 10));

    offset = copy->uri - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "uri", 3));

    offset = copy->connection->address - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "::", 2));

    offset = copy->description->media.name - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "audio", 5));

    offset = copy->description->media.protocol - (char *)sess->buffer->start;
    testrun(0 == strncmp((char *)sess->buffer->start + offset, "RTP/AVP", 7));

    testrun(NULL == ov_sdp_session_free(copy));

    // no copy of a version which is no SDP, the source is unchanged
    session->version = 3;
    testrun(NULL == ov_sdp_session_copy(session));
    testrun(0 == strcmp(session->name, "name"));
    testrun(session->description);

    testrun(NULL == ov_sdp_session_free(session));
    dict = ov_sdp_bandwidth_free(dict);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static int check_persist_and_copy_wipe_strings(void) {

    /* The SDP written for persist and copy holds ICE credentials and DTLS
     * fingerprints: it is set to 0 before it is freed. */

    const char *in = "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
                     "a=ice-pwd:secretsecretsecretsecret00\r\n";

    ov_sdp_session *session = ov_sdp_parse(in, strlen(in));
    testrun(session);

    wiped_frees = 0;
    wiped_nonzero = 0;

    ov_sdp_session *copy = ov_sdp_session_copy(session);
    testrun(copy);
    testrun(1 == wiped_frees);
    testrun(0 == wiped_nonzero);

    session->name = "changed";
    testrun(ov_sdp_session_persist(session));
    testrun(2 == wiped_frees);
    testrun(0 == wiped_nonzero);
    testrun(0 == strcmp("changed", session->name));

    // a failed persist frees (and wipes) the string too
    fake_parse_fails = true;
    session->name = "again";
    testrun(!ov_sdp_session_persist(session));
    fake_parse_fails = false;
    testrun(3 == wiped_frees);
    testrun(0 == wiped_nonzero);

    ov_sdp_session_free(copy);
    ov_sdp_session_free(session);
    return testrun_log_success();
}

/*
 *      ROUND TRIP PROPERTY
 *
 *      Whatever ov_sdp_stringify accepts, ov_sdp_parse MUST accept, and the
 *      parsed session MUST be equal to the one written. ov_sdp_session_persist
 *      and ov_sdp_session_copy are a stringify followed by a parse: each
 *      difference between the two is a session which empties itself when it
 *      is persisted.
 */

static bool rt_str_equal(const char *a, const char *b) {

    if (!a || !b)
        return a == b;

    return 0 == strcmp(a, b);
}

/*----------------------------------------------------------------------------*/

static bool rt_list_equal(const ov_sdp_list *a, const ov_sdp_list *b,
                          bool empty_value_is_none) {

    while (a && b) {

        if (!rt_str_equal(a->key, b->key))
            return false;

        const char *va = a->value;
        const char *vb = b->value;

        /* an attribute without a value and one with an empty value are
         * the same line "a=key" */

        if (empty_value_is_none) {
            if (va && (0 == va[0]))
                va = NULL;
            if (vb && (0 == vb[0]))
                vb = NULL;
        }

        if (!rt_str_equal(va, vb))
            return false;

        a = ov_node_next((ov_sdp_list *)a);
        b = ov_node_next((ov_sdp_list *)b);
    }

    return (NULL == a) && (NULL == b);
}

/*----------------------------------------------------------------------------*/

static bool rt_connection_equal(const ov_sdp_connection *a,
                                const ov_sdp_connection *b) {

    while (a && b) {

        if (!rt_str_equal(a->nettype, b->nettype) ||
            !rt_str_equal(a->addrtype, b->addrtype) ||
            !rt_str_equal(a->address, b->address))
            return false;

        a = ov_node_next((ov_sdp_connection *)a);
        b = ov_node_next((ov_sdp_connection *)b);
    }

    return (NULL == a) && (NULL == b);
}

/*----------------------------------------------------------------------------*/

static bool rt_bandwidth_entry_in_other(const void *key, void *value,
                                        void *data) {

    if (!key)
        return true;

    ov_dict *other = data;

    if (!ov_dict_is_set(other, key))
        return false;

    return value == ov_dict_get(other, key);
}

/*----------------------------------------------------------------------------*/

static bool rt_bandwidth_equal(ov_dict *a, ov_dict *b) {

    /* no dict and an empty dict are both "no b= line" */

    int64_t ca = a ? ov_dict_count(a) : 0;
    int64_t cb = b ? ov_dict_count(b) : 0;

    if (ca != cb)
        return false;

    if (0 == ca)
        return true;

    return ov_dict_for_each(a, b, rt_bandwidth_entry_in_other);
}

/*----------------------------------------------------------------------------*/

static bool rt_session_equal(const ov_sdp_session *a,
                             const ov_sdp_session *b) {

    if (!a || !b)
        return false;

    if (a->version != b->version)
        return false;

    if (!rt_str_equal(a->name, b->name) ||
        !rt_str_equal(a->origin.name, b->origin.name) ||
        (a->origin.id != b->origin.id) ||
        (a->origin.version != b->origin.version) ||
        !rt_str_equal(a->origin.connection.nettype,
                      b->origin.connection.nettype) ||
        !rt_str_equal(a->origin.connection.addrtype,
                      b->origin.connection.addrtype) ||
        !rt_str_equal(a->origin.connection.address,
                      b->origin.connection.address))
        return false;

    if (!rt_str_equal(a->info, b->info) || !rt_str_equal(a->uri, b->uri) ||
        !rt_str_equal(a->key, b->key))
        return false;

    if (!rt_connection_equal(a->connection, b->connection))
        return false;

    if (!rt_list_equal(a->email, b->email, false) ||
        !rt_list_equal(a->phone, b->phone, false) ||
        !rt_list_equal(a->attributes, b->attributes, true))
        return false;

    if (!rt_bandwidth_equal(a->bandwidth, b->bandwidth))
        return false;

    const ov_sdp_time *ta = a->time;
    const ov_sdp_time *tb = b->time;

    while (ta && tb) {

        if ((ta->start != tb->start) || (ta->stop != tb->stop))
            return false;

        if (!rt_list_equal(ta->repeat, tb->repeat, false) ||
            !rt_list_equal(ta->zone, tb->zone, false))
            return false;

        ta = ov_node_next((ov_sdp_time *)ta);
        tb = ov_node_next((ov_sdp_time *)tb);
    }

    if (ta || tb)
        return false;

    const ov_sdp_description *da = a->description;
    const ov_sdp_description *db = b->description;

    while (da && db) {

        if (!rt_str_equal(da->media.name, db->media.name) ||
            !rt_str_equal(da->media.protocol, db->media.protocol) ||
            (da->media.port != db->media.port) ||
            (da->media.port2 != db->media.port2) ||
            !rt_list_equal(da->media.formats, db->media.formats, false))
            return false;

        if (!rt_str_equal(da->info, db->info) ||
            !rt_str_equal(da->key, db->key))
            return false;

        if (!rt_connection_equal(da->connection, db->connection) ||
            !rt_bandwidth_equal(da->bandwidth, db->bandwidth) ||
            !rt_list_equal(da->attributes, db->attributes, true))
            return false;

        da = ov_node_next((ov_sdp_description *)da);
        db = ov_node_next((ov_sdp_description *)db);
    }

    return (NULL == da) && (NULL == db);
}

/*----------------------------------------------------------------------------*/

static ov_sdp_list *rt_list_add(ov_sdp_list **head, const char *key,
                                const char *value) {

    ov_sdp_list *node = ov_sdp_list_create();
    if (!node)
        return NULL;

    node->key = key;
    node->value = value;

    void *h = *head;
    if (!ov_node_push(&h, node)) {
        ov_sdp_list_free(node);
        return NULL;
    }
    *head = h;
    return node;
}

/*----------------------------------------------------------------------------*/

static ov_sdp_connection *rt_connection_add(ov_sdp_connection **head,
                                            const char *nettype,
                                            const char *addrtype,
                                            const char *address) {

    ov_sdp_connection *node = ov_sdp_connection_create();
    if (!node)
        return NULL;

    node->nettype = nettype;
    node->addrtype = addrtype;
    node->address = address;

    void *h = *head;
    if (!ov_node_push(&h, node)) {
        ov_sdp_connection_free(node);
        return NULL;
    }
    *head = h;
    return node;
}

/*----------------------------------------------------------------------------*/

/* slots of a full session a candidate string is written to */

typedef enum {

    RT_NAME = 0,
    RT_ORIGIN_NAME,
    RT_ORIGIN_NETTYPE,
    RT_ORIGIN_ADDRTYPE,
    RT_ORIGIN_ADDRESS,
    RT_INFO,
    RT_URI,
    RT_KEY,
    RT_CONNECTION_NETTYPE,
    RT_CONNECTION_ADDRTYPE,
    RT_CONNECTION_ADDRESS,
    RT_EMAIL,
    RT_PHONE,
    RT_ATTRIBUTE_KEY,
    RT_ATTRIBUTE_VALUE,
    RT_REPEAT_KEY,
    RT_REPEAT_VALUE,
    RT_ZONE_KEY,
    RT_ZONE_VALUE,
    RT_MEDIA_NAME,
    RT_MEDIA_PROTOCOL,
    RT_MEDIA_FORMAT,
    RT_MEDIA_INFO,
    RT_MEDIA_KEY,
    RT_MEDIA_CONNECTION_NETTYPE,
    RT_MEDIA_CONNECTION_ADDRTYPE,
    RT_MEDIA_CONNECTION_ADDRESS,
    RT_MEDIA_ATTRIBUTE_KEY,
    RT_MEDIA_ATTRIBUTE_VALUE,
    RT_SLOTS

} rt_slot;

/*----------------------------------------------------------------------------*/

/* A session with every element set. All strings are literals: nothing of
 * it is owned by the session. */

static ov_sdp_session *rt_session_full(const char **slots[RT_SLOTS]) {

    ov_sdp_session *s = ov_sdp_session_create();
    if (!s)
        return NULL;

    s->version = 0;
    s->name = "name";
    s->origin.name = "origin";
    s->origin.id = 2890844526;
    s->origin.version = 2890842807;
    s->origin.connection.nettype = "IN";
    s->origin.connection.addrtype = "IP4";
    s->origin.connection.address = "10.47.16.5";
    s->info = "some info";
    s->uri = "http://www.example.com/seminars/sdp.pdf";
    s->key = "prompt";

    if (!rt_connection_add(&s->connection, "IN", "IP4", "224.2.17.12/127"))
        goto error;

    ov_sdp_list *email =
        rt_list_add(&s->email, NULL, "j.doe@example.com (Jane Doe)");
    ov_sdp_list *phone = rt_list_add(&s->phone, NULL, "+1 617 555-6011");
    if (!email || !phone)
        goto error;
    if (!rt_list_add(&s->email, NULL, "Jane Doe <j.doe@example.com>") ||
        !rt_list_add(&s->phone, NULL, "+49 30 1234567"))
        goto error;

    s->bandwidth = ov_sdp_bandwidth_create();
    if (!s->bandwidth ||
        !ov_dict_set(s->bandwidth, strdup("AS"), (void *)(intptr_t)64, NULL) ||
        !ov_dict_set(s->bandwidth, strdup("CT"), (void *)(intptr_t)128, NULL))
        goto error;

    ov_sdp_time *t1 = ov_sdp_time_create();
    ov_sdp_time *t2 = ov_sdp_time_create();
    if (!t1 || !t2) {
        ov_sdp_time_free(t1);
        ov_sdp_time_free(t2);
        goto error;
    }

    void *head = NULL;
    ov_node_push(&head, t1);
    ov_node_push(&head, t2);
    s->time = head;

    t1->start = 3034423619;
    t1->stop = 3042462419;
    t2->start = 0;
    t2->stop = 0;

    ov_sdp_list *repeat = rt_list_add(&t1->repeat, "604800", "3600 0 90000");
    ov_sdp_list *zone = rt_list_add(&t2->zone, "2882844526", "-1h");
    if (!repeat || !zone)
        goto error;
    if (!rt_list_add(&t1->repeat, "7d", "1h 0 25h") ||
        !rt_list_add(&t2->repeat, "1d", "1h 0") ||
        !rt_list_add(&t2->zone, "2898848070", "0"))
        goto error;

    ov_sdp_list *attr = rt_list_add(&s->attributes, "tool", "some tool 1.0");
    if (!attr || !rt_list_add(&s->attributes, "recvonly", NULL))
        goto error;

    ov_sdp_description *d1 = ov_sdp_description_create();
    ov_sdp_description *d2 = ov_sdp_description_create();
    if (!d1 || !d2) {
        ov_sdp_description_free(d1);
        ov_sdp_description_free(d2);
        goto error;
    }

    head = NULL;
    ov_node_push(&head, d1);
    ov_node_push(&head, d2);
    s->description = head;

    d1->media.name = "audio";
    d1->media.protocol = "RTP/AVP";
    d1->media.port = 49170;
    d1->media.port2 = 2;
    ov_sdp_list *format = rt_list_add(&d1->media.formats, NULL, "0");
    if (!format || !rt_list_add(&d1->media.formats, NULL, "100"))
        goto error;

    d1->info = "media info";
    d1->key = "clear:secret";

    ov_sdp_connection *mc =
        rt_connection_add(&d1->connection, "IN", "IP4", "233.252.0.1/127");
    if (!mc || !rt_connection_add(&d1->connection, "IN", "IP6", "ff00::db8"))
        goto error;

    d1->bandwidth = ov_sdp_bandwidth_create();
    if (!d1->bandwidth ||
        !ov_dict_set(d1->bandwidth, strdup("AS"), (void *)(intptr_t)1, NULL))
        goto error;

    ov_sdp_list *mattr =
        rt_list_add(&d1->attributes, "rtpmap", "100 opus/48000/2");
    if (!mattr || !rt_list_add(&d1->attributes, "sendrecv", NULL))
        goto error;

    d2->media.name = "video";
    d2->media.protocol = "udp";
    d2->media.port = 0;
    if (!rt_list_add(&d2->media.formats, NULL, "31"))
        goto error;

    if (slots) {

        slots[RT_NAME] = &s->name;
        slots[RT_ORIGIN_NAME] = &s->origin.name;
        slots[RT_ORIGIN_NETTYPE] = &s->origin.connection.nettype;
        slots[RT_ORIGIN_ADDRTYPE] = &s->origin.connection.addrtype;
        slots[RT_ORIGIN_ADDRESS] = &s->origin.connection.address;
        slots[RT_INFO] = &s->info;
        slots[RT_URI] = &s->uri;
        slots[RT_KEY] = &s->key;
        slots[RT_CONNECTION_NETTYPE] = &s->connection->nettype;
        slots[RT_CONNECTION_ADDRTYPE] = &s->connection->addrtype;
        slots[RT_CONNECTION_ADDRESS] = &s->connection->address;
        slots[RT_EMAIL] = &email->value;
        slots[RT_PHONE] = &phone->value;
        slots[RT_ATTRIBUTE_KEY] = &attr->key;
        slots[RT_ATTRIBUTE_VALUE] = &attr->value;
        slots[RT_REPEAT_KEY] = &repeat->key;
        slots[RT_REPEAT_VALUE] = &repeat->value;
        slots[RT_ZONE_KEY] = &zone->key;
        slots[RT_ZONE_VALUE] = &zone->value;
        slots[RT_MEDIA_NAME] = &d1->media.name;
        slots[RT_MEDIA_PROTOCOL] = &d1->media.protocol;
        slots[RT_MEDIA_FORMAT] = &format->value;
        slots[RT_MEDIA_INFO] = &d1->info;
        slots[RT_MEDIA_KEY] = &d1->key;
        slots[RT_MEDIA_CONNECTION_NETTYPE] = &mc->nettype;
        slots[RT_MEDIA_CONNECTION_ADDRTYPE] = &mc->addrtype;
        slots[RT_MEDIA_CONNECTION_ADDRESS] = &mc->address;
        slots[RT_MEDIA_ATTRIBUTE_KEY] = &mattr->key;
        slots[RT_MEDIA_ATTRIBUTE_VALUE] = &mattr->value;
    }

    return s;
error:
    ov_sdp_session_free(s);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* -1: the round trip failed, 0: not accepted by stringify, 1: round trip ok */

static int rt_check(ov_sdp_session *session, const char *what, int slot,
                    const char *value) {

    int result = -1;
    char *again = NULL;
    ov_sdp_session *parsed = NULL;
    ov_sdp_session *copy = NULL;

    char *string = ov_sdp_stringify(session, false);
    if (!string)
        return 0;

    parsed = ov_sdp_parse(string, strlen(string));

    if (!parsed) {
        fprintf(stderr, "%s %i |%s|: written, but NOT parsed:\n%s\n", what,
                slot, value ? value : "", string);
        goto done;
    }

    if (!ov_sdp_validate(string, strlen(string))) {
        fprintf(stderr, "%s %i |%s|: written, but NOT valid:\n%s\n", what,
                slot, value ? value : "", string);
        goto done;
    }

    if (!rt_session_equal(session, parsed)) {
        fprintf(stderr, "%s %i |%s|: parsed session differs:\n%s\n", what,
                slot, value ? value : "", string);
        goto done;
    }

    again = ov_sdp_stringify(parsed, false);
    if (!again || (0 != strcmp(string, again))) {
        fprintf(stderr, "%s %i |%s|: second string differs:\n%s\n%s\n", what,
                slot, value ? value : "", string, again ? again : "(null)");
        goto done;
    }

    copy = ov_sdp_session_copy(session);
    if (!copy || !rt_session_equal(session, copy)) {
        fprintf(stderr, "%s %i |%s|: copy differs\n", what, slot,
                value ? value : "");
        goto done;
    }

    /* persist as last step: the session points to its own buffer then */

    if (!ov_sdp_session_persist(session) ||
        !rt_session_equal(session, parsed)) {
        fprintf(stderr, "%s %i |%s|: persist differs\n", what, slot,
                value ? value : "");
        goto done;
    }

    result = 1;

done:
    free(string);
    free(again);
    ov_sdp_session_free(parsed);
    ov_sdp_session_free(copy);
    return result;
}

/*----------------------------------------------------------------------------*/

int check_round_trip_property(void) {

    const char **slots[RT_SLOTS] = {0};

    /* the full session itself */

    ov_sdp_session *session = rt_session_full(slots);
    testrun(session);
    testrun(1 == rt_check(session, "full", 0, NULL));
    testrun(NULL == ov_sdp_session_free(session));

    /* the minimal session */

    session = ov_sdp_session_create();
    testrun(session);
    session->name = " ";
    session->origin.name = "-";
    session->origin.connection.nettype = "IN";
    session->origin.connection.addrtype = "IP6";
    session->origin.connection.address = "::";
    session->time = ov_sdp_time_create();
    testrun(1 == rt_check(session, "minimal", 0, NULL));
    testrun(NULL == ov_sdp_session_free(session));

    /* each string of the session set to each candidate: most are refused
     * by ov_sdp_stringify, what is written MUST come back */

    char big[3000] = {0};
    memset(big, 'a', sizeof(big) - 1);

    const char *candidates[] = {
        "",
        " ",
        "  ",
        "a",
        "-",
        "0",
        "1",
        "a b",
        " a",
        "a ",
        "a  b",
        "a:b",
        ":",
        ":a",
        "a:",
        "a: b",
        "a::b",
        "a=b",
        "=",
        "a/b",
        "/",
        "a/",
        "/a",
        "\t",
        "a\tb",
        "a\rb",
        "a\nb",
        "a\r\nb",
        "a\r\n",
        "\xc3\xa4",
        "\xff",
        "\x7f",
        "\x01",
        "IN",
        "IP4",
        "IP6",
        "in",
        "ip4",
        "127.0.0.1",
        "255.255.255.255",
        "256.0.0.1",
        "1.2.3",
        "0.0.0.0",
        "224.2.1.1",
        "224.2.1.1/127",
        "224.2.1.1/127/3",
        "224.2.1.1/0",
        "224.2.1.1/255",
        "224.2.1.1/256",
        "224.2.1.1/127/0",
        "224.2.1.1/",
        "10.0.0.1/127",
        "::",
        "::1",
        "ff15::101",
        "ff15::101/3",
        "ff15::101/",
        "2001:db8::1",
        "1:2:3:4:5:6:7:8",
        "::ffff:1.2.3.4",
        "host",
        "host.example.com",
        "host.example.com/3",
        "host.",
        ".host",
        "a_b.example",
        "j.doe@example.com",
        "j.doe@example.com (Jane Doe)",
        "Jane Doe <j.doe@example.com>",
        "<j.doe@example.com>",
        "j.doe@example.com ()",
        "@",
        "+1 617 555-6011",
        "+49-30-1234",
        "+1 617 555-6011 (Jane)",
        "Jane <+1 617 555-6011>",
        "617 555-6011",
        "+",
        "prompt",
        "clear:x",
        "clear:",
        "clear:a b",
        "base64:AAAA",
        "base64:",
        "base64:A",
        "uri:http://example.com",
        "uri:",
        "unknown:x",
        "http://example.com/a?b=c#d",
        "7d",
        "1h",
        "25h",
        "90m",
        "30s",
        "-1h",
        "-0",
        "01",
        "1x",
        "d",
        "3600",
        "604800",
        "3600 0 90000",
        "1h 0 25h",
        "1h 0",
        "1h",
        "1h  0",
        " 1h 0",
        "1h 0 ",
        "1h -1h",
        "2882844526",
        "0000000000",
        "999999999",
        "12345678901",
        "18446744073709551615",
        "18446744073709551616",
        "99999999999999999999999",
        "RTP/AVP",
        "RTP/SAVPF",
        "UDP/TLS/RTP/SAVPF",
        "udp",
        "RTP/",
        "/RTP",
        "RTP//AVP",
        "audio",
        "opus/48000/2",
        "100 opus/48000/2",
        "candidate:1 1 UDP 2130706431 10.0.0.1 8998 typ host",
        "*",
        "!#$%&'*+-.^_`{|}~",
        "a(b",
        "a,b",
        "a;b",
        "a@b",
        "a[b]",
        "a\"b",
        "a\\b",
        "a<b>",
        "a?b",
        big,
    };

    size_t written = 0;

    for (int slot = 0; slot < RT_SLOTS; slot++) {

        for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]);
             i++) {

            session = rt_session_full(slots);
            testrun(session);

            *slots[slot] = candidates[i];

            int r = rt_check(session, "slot", slot, candidates[i]);
            testrun(-1 != r);
            if (1 == r)
                written++;

            testrun(NULL == ov_sdp_session_free(session));
        }
    }

    /* the property was checked, not only refused */
    testrun(written > (size_t)(4 * RT_SLOTS));

    /* the numbers */

    const uint64_t numbers[] = {0,
                                1,
                                9,
                                10,
                                999999999,
                                1000000000,
                                9999999999,
                                10000000000,
                                (uint64_t)INT32_MAX,
                                (uint64_t)UINT32_MAX,
                                (uint64_t)UINT32_MAX + 1,
                                (uint64_t)INT64_MAX - 1,
                                (uint64_t)INT64_MAX,
                                (uint64_t)INT64_MAX + 1,
                                UINT64_MAX - 1,
                                UINT64_MAX};

    written = 0;

    for (int field = 0; field < 6; field++) {

        for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {

            session = rt_session_full(slots);
            testrun(session);

            switch (field) {

                case 0:
                    session->origin.id = numbers[i];
                    break;
                case 1:
                    session->origin.version = numbers[i];
                    break;
                case 2:
                    session->time->start = numbers[i];
                    break;
                case 3:
                    session->time->stop = numbers[i];
                    break;
                case 4:
                    testrun(ov_dict_set(session->bandwidth, strdup("AS"),
                                        (void *)(uintptr_t)numbers[i],
                                        NULL));
                    break;
                case 5:
                    testrun(ov_dict_set(session->description->bandwidth,
                                        strdup("AS"),
                                        (void *)(uintptr_t)numbers[i],
                                        NULL));
                    break;
            }

            int r = rt_check(session, "number", field, NULL);
            if (-1 == r)
                fprintf(stderr, "number %" PRIu64 "\n", numbers[i]);
            testrun(-1 != r);
            if (1 == r)
                written++;

            testrun(NULL == ov_sdp_session_free(session));
        }
    }

    testrun(written > 12);

    const uint16_t ports[] = {0, 1, 2, 9, 255, 256, 1024, 32767,
                              32768, 65534, 65535};

    for (size_t i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {

        for (size_t k = 0; k < sizeof(ports) / sizeof(ports[0]); k++) {

            session = rt_session_full(slots);
            testrun(session);

            session->description->media.port = ports[i];
            session->description->media.port2 = ports[k];

            int r = rt_check(session, "port", ports[i], NULL);
            if (-1 == r)
                fprintf(stderr, "port %i/%i\n", ports[i], ports[k]);
            testrun(1 == r);

            testrun(NULL == ov_sdp_session_free(session));
        }
    }

    /* the lists: none, one, many (more than the first buffer holds) */

    for (size_t items = 0; items < 400; items += 57) {

        session = rt_session_full(slots);
        testrun(session);

        for (size_t i = 0; i < items; i++) {

            testrun(rt_list_add(&session->attributes, "key", "value"));
            testrun(rt_list_add(&session->email, NULL, "a@example.com"));
            testrun(rt_list_add(&session->phone, NULL, "+1 2"));
            testrun(rt_list_add(&session->time->repeat, "1d", "1h 0"));
            testrun(rt_list_add(&session->description->media.formats, NULL,
                                "96"));
            testrun(rt_list_add(&session->description->attributes, "k", ""));
            testrun(rt_connection_add(&session->description->connection,
                                      "IN", "IP4", "233.252.0.2/127"));
        }

        testrun(1 == rt_check(session, "lists", (int)items, NULL));
        testrun(NULL == ov_sdp_session_free(session));
    }

    /* empty optional containers are no line at all */

    session = rt_session_full(slots);
    testrun(session);
    ov_dict_clear(session->bandwidth);
    ov_dict_clear(session->description->bandwidth);
    testrun(1 == rt_check(session, "empty bandwidth", 0, NULL));
    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sdp_session_create);
    testrun_test(test_ov_sdp_enable_caching);
    testrun_test(test_ov_sdp_disable_caching);
    testrun_test(test_ov_sdp_buffer_create);
    testrun_test(test_ov_sdp_buffer_free);
    testrun_test(test_ov_sdp_description_create);
    testrun_test(test_ov_sdp_description_free);
    testrun_test(test_ov_sdp_bandwidth_create);
    testrun_test(test_ov_sdp_bandwidth_free);
    testrun_test(test_ov_sdp_list_create);
    testrun_test(test_ov_sdp_list_free);
    testrun_test(test_ov_sdp_time_create);
    testrun_test(test_ov_sdp_time_free);
    testrun_test(test_ov_sdp_connection_create);
    testrun_test(test_ov_sdp_connection_free);
    testrun_test(test_ov_sdp_session_cast);
    testrun_test(test_ov_sdp_session_clear);
    testrun_test(test_ov_sdp_session_free);
    testrun_test(test_ov_sdp_session_persist);
    testrun_test(test_ov_sdp_session_copy);
    testrun_test(check_round_trip_property);
    testrun_test(check_persist_and_copy_wipe_strings);

    return testrun_counter;
}

testrun_run(all_tests);
