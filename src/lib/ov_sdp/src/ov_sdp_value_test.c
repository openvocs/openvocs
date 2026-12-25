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
        @file           ov_sdp_value_test.c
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
#include "ov_sdp_value.c"
#include <ov_test/testrun.h>
#include "../include/ov_sdp_attribute.h"

int test_ov_sdp_to_value(void) {

    ov_value *value = NULL;

    ov_sdp_session *session = NULL;
    ov_sdp_session *reparsed = NULL;

    ov_sdp_list *node = NULL;
    ov_sdp_connection *connection = NULL;
    ov_sdp_description *description = NULL;
    ov_sdp_time *time = NULL;

    char *output = NULL;
    char *expect = NULL;

    session = ov_sdp_session_create();
    session->time = calloc(1, sizeof(ov_sdp_time));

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

    time = calloc(1, sizeof(ov_sdp_time));
    time->start = 1234567890;
    time->stop = 1234567890;
    testrun(ov_node_push((void **)&session->time, time));

    /*
     *  Check minimal
     */

    expect = ov_sdp_stringify(session, false);
    testrun(expect);

    // testrun_log("\nexpect ->\n%s\n", expect);

    value = ov_sdp_to_value(session);
    testrun(value);

    output = ov_value_json_encode(value);
    // testrun_log("\n------\n%s\n", output);
    output = ov_data_pointer_free(output);

    reparsed = ov_sdp_from_value(value);
    testrun(reparsed);

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    output = ov_data_pointer_free(output);
    expect = ov_data_pointer_free(expect);
    value = ov_value_free(value);
    reparsed = ov_sdp_session_free(reparsed);

    session->info = "info";
    session->uri = "http://openvocs.org";

    session->email = calloc(1, sizeof(ov_sdp_list));
    session->email->value = "someone@mail";
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "someoneelse@mail";
    testrun(ov_node_push((void **)&session->email, node));
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "anotherone@mail";
    testrun(ov_node_push((void **)&session->email, node));

    session->phone = calloc(1, sizeof(ov_sdp_list));
    session->phone->value = "+1234";
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "+5678(name)";
    testrun(ov_node_push((void **)&session->phone, node));

    session->connection = calloc(1, sizeof(ov_sdp_connection));
    session->connection->nettype = "IN";
    session->connection->addrtype = "IP4";
    session->connection->address = "0.0.0.0";

    session->bandwidth = ov_dict_create(ov_dict_string_key_config(255));
    testrun(ov_dict_set(session->bandwidth, strdup("1"), (void *)1, NULL));
    testrun(ov_dict_set(session->bandwidth, strdup("2"), (void *)2, NULL));
    testrun(ov_dict_set(session->bandwidth, strdup("3"), (void *)3, NULL));

    node = calloc(1, sizeof(ov_sdp_list));
    node->key = "1";
    node->value = "1s 1d 1m";
    testrun(ov_node_push((void **)&session->time->repeat, node));
    node = calloc(1, sizeof(ov_sdp_list));
    node->key = "2";
    node->value = "2s 2d 2m";
    testrun(ov_node_push((void **)&session->time->repeat, node));

    node = calloc(1, sizeof(ov_sdp_list));
    node->key = "2882844526";
    node->value = "-25s";
    // z= belongs to the last t= block (RFC 8866 5)
    testrun(ov_node_push((void **)&time->zone, node));

    testrun(ov_sdp_attribute_add(&session->attributes, "1", NULL));
    testrun(ov_sdp_attribute_add(&session->attributes, "2", "1"));
    testrun(ov_sdp_attribute_add(&session->attributes, "2", "2"));
    testrun(ov_sdp_attribute_add(&session->attributes, "2", "3"));
    testrun(ov_sdp_attribute_add(&session->attributes, "3", "3"));
    testrun(ov_sdp_attribute_add(&session->attributes, "4", NULL));

    /*
     *  Check without description
     */

    expect = ov_sdp_stringify(session, false);
    testrun(expect);

    // testrun_log("\nexpect ->\n%s\n", expect);

    value = ov_sdp_to_value(session);
    testrun(value);

    // ov_value_dump(stdout, value);

    output = ov_value_json_encode(value);
    // testrun_log("\n------\n%s\n", output);
    output = ov_data_pointer_free(output);

    reparsed = ov_sdp_from_value(value);
    testrun(reparsed);

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    output = ov_data_pointer_free(output);
    expect = ov_data_pointer_free(expect);
    value = ov_value_free(value);
    reparsed = ov_sdp_session_free(reparsed);

    // testrun_log("CHECK with DESCRIPTION");

    /*
     *  Check with description
     */

    session->description = calloc(1, sizeof(ov_sdp_description));
    session->description->media.name = "audio";
    session->description->media.protocol = "RTP/AVP";
    session->description->media.port = 12345;
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "100";
    testrun(ov_node_push((void **)&session->description->media.formats, node));
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "101";
    testrun(ov_node_push((void **)&session->description->media.formats, node));
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "102";
    testrun(ov_node_push((void **)&session->description->media.formats, node));

    expect = ov_sdp_stringify(session, false);
    testrun(expect);

    // testrun_log("\nexpect ->\n%s\n", expect);

    value = ov_sdp_to_value(session);
    testrun(value);
    testrun(0 < ov_value_object_count(value));

    output = ov_value_json_encode(value);
    // testrun_log("\n------\n%s\n", output);
    output = ov_data_pointer_free(output);

    reparsed = ov_sdp_from_value(value);
    testrun(reparsed);

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    output = ov_data_pointer_free(output);
    expect = ov_data_pointer_free(expect);
    value = ov_value_free(value);
    reparsed = ov_sdp_session_free(reparsed);

    session->description->info = "info";
    session->description->key = "prompt";
    session->description->connection = calloc(1, sizeof(ov_sdp_connection));
    session->description->connection->nettype = "IN";
    session->description->connection->addrtype = "IP4";
    session->description->connection->address = "0.0.0.0";
    session->description->bandwidth =
        ov_dict_create(ov_dict_string_key_config(255));
    testrun(ov_dict_set(session->description->bandwidth, strdup("1"), (void *)1,
                        NULL));
    testrun(ov_dict_set(session->description->bandwidth, strdup("2"), (void *)2,
                        NULL));
    testrun(ov_dict_set(session->description->bandwidth, strdup("3"), (void *)3,
                        NULL));
    testrun(
        ov_sdp_attribute_add(&session->description->attributes, "1", "one"));
    testrun(ov_sdp_attribute_add(&session->description->attributes, "2", "x"));
    testrun(ov_sdp_attribute_add(&session->description->attributes, "2", "y"));

    description = calloc(1, sizeof(ov_sdp_description));
    testrun(ov_node_push((void **)&session->description, description));

    description->media.name = "video";
    description->media.protocol = "RTP/AVP";
    description->media.port = 1;
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "101";
    testrun(ov_node_push((void **)&description->media.formats, node));

    connection = calloc(1, sizeof(ov_sdp_connection));
    testrun(connection);
    testrun(ov_node_push((void **)&description->connection, connection));
    connection->nettype = "1";
    connection->addrtype = "2";
    connection->address = "3";

    connection = calloc(1, sizeof(ov_sdp_connection));
    testrun(connection);
    testrun(ov_node_push((void **)&description->connection, connection));
    connection->nettype = "4";
    connection->addrtype = "5";
    connection->address = "6";

    expect = ov_sdp_stringify(session, false);
    testrun(expect);

    // testrun_log("\nexpect ->\n%s\n", expect);

    reparsed = NULL;

    value = ov_sdp_to_value(session);
    testrun(value);

    output = ov_value_json_encode(value);
    // testrun_log("\n------\n%s\n", output);
    output = ov_data_pointer_free(output);

    reparsed = ov_sdp_from_value(value);
    testrun(reparsed);

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    output = ov_data_pointer_free(output);

    expect = ov_data_pointer_free(expect);
    value = ov_value_free(value);
    testrun(NULL == ov_sdp_session_free(reparsed));
    testrun(NULL == ov_sdp_session_free(session));
    return testrun_log_success();
}

int test_ov_sdp_json_zone_without_repeat(void) {

    /* json_parse_time checked the repeat array for the zone list, so a t=
     * block with z= but without r= failed to load from JSON */

    const char *sdp = "v=0\r\n"
                      "o=- 1 1 IN IP4 1.2.3.4\r\n"
                      "s=x\r\n"
                      "t=2873397496 2873404696\r\n"
                      "z=2882844526 -1h 2898848070 0\r\n";

    ov_sdp_session *session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);

    ov_value *value = ov_sdp_to_value(session);
    testrun(value);

    ov_sdp_session *reparsed = ov_sdp_from_value(value);
    testrun(reparsed);
    testrun(reparsed->time);
    testrun(NULL == reparsed->time->repeat);
    testrun(reparsed->time->zone);

    char *out = ov_sdp_stringify(reparsed, false);
    testrun(out);
    testrun(NULL != strstr(out, "z=2882844526 -1h 2898848070 0\r\n"));
    out = ov_data_pointer_free(out);

    reparsed = ov_sdp_session_free(reparsed);
    value = ov_value_free(value);
    session = ov_sdp_session_free(session);

    return testrun_log_success();
}

int test_ov_sdp_session_from_value(void) {

    char *string = "v=0\\r\\n"
                   "o=u 1 2 n a x\\r\\n"
                   "s=n\\r\\n"
                   "t=0 0\\r\\n";

    ov_value *obj = NULL;
    ov_value *val = ov_value_string(string);
    testrun(val);

    obj = ov_value_object();
    testrun(ov_value_object_set(obj, OV_KEY_SDP, val));

    testrun(NULL == ov_sdp_session_from_value(NULL));

    ov_sdp_session *session = ov_sdp_session_from_value(val);
    testrun(session);
    session = ov_sdp_session_free(session);

    session = ov_sdp_session_from_value(obj);
    testrun(session);
    session = ov_sdp_session_free(session);

    obj = ov_value_free(obj);
    obj = ov_value_object();
    testrun(NULL == ov_sdp_session_from_value(obj));
    obj = ov_value_free(obj);

    string = "v=0\\r\\n"
             "o=- 0 0 IN IP4 0.0.0.0\\r\\n"
             "s=-\\r\\n"
             "t=0 0\\r\\n"
             "m=audio 0 UDP/TLS/RTP/SAVPF 100\\r\\n"
             "a=rtpmap:100 opus/48000/2\\r\\n"
             "a=fmtp:100 maxplaybackrate=48000;useinbandfec=1\\r\\n";

    val = ov_value_string(string);
    testrun(val);

    session = ov_sdp_session_from_value(val);
    testrun(session);
    session = ov_sdp_session_free(session);
    val = ov_value_free(val);

    // plain, bare LF (as ov_sdp_parse) and escaped line ends, with and
    // without the last one

    const char *sdp[] = {"v=0\r\no=u 1 2 n a x\r\ns=n\r\nt=0 0\r\n",
                         "v=0\r\no=u 1 2 n a x\r\ns=n\r\nt=0 0",
                         "v=0\no=u 1 2 n a x\ns=n\nt=0 0\n",
                         "v=0\no=u 1 2 n a x\ns=n\nt=0 0",
                         "v=0\\r\\no=u 1 2 n a x\\r\\ns=n\\r\\nt=0 0"};

    for (size_t i = 0; i < sizeof(sdp) / sizeof(sdp[0]); i++) {

        val = ov_value_string(sdp[i]);
        session = ov_sdp_session_from_value(val);
        testrun(session);
        session = ov_sdp_session_free(session);
        val = ov_value_free(val);
    }

    val = ov_value_string("");
    testrun(NULL == ov_sdp_session_from_value(val));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_session_to_value(void) {

    char *string = "v=0\\r\\n"
                   "o=u 1 2 n a x\\r\\n"
                   "s=n\\r\\n"
                   "t=0 0\\r\\n";

    ov_value *val = ov_value_string(string);
    testrun(val);

    ov_sdp_session *session = ov_sdp_session_from_value(val);
    testrun(session);

    ov_value *out = ov_sdp_session_to_value(session);
    testrun(out);
    // plain line ends as content, escaped once when encoded
    const char *plain = "v=0\r\n"
                        "o=u 1 2 n a x\r\n"
                        "s=n\r\n"
                        "t=0 0\r\n";
    testrun(0 == strcmp(ov_value_get_string(out), plain));

    char *encoded = ov_value_json_encode(out);
    testrun(encoded);
    testrun(strstr(encoded, "v=0\\r\\no=u"));
    testrun(NULL == strstr(encoded, "\\\\"));

    ov_value *decoded = ov_value_json_parse(encoded, strlen(encoded), ov_value_config_default(), NULL);
    testrun(decoded);
    testrun(0 == strcmp(ov_value_get_string(decoded), plain));

    ov_sdp_session *copy = ov_sdp_session_from_value(decoded);
    testrun(copy);
    copy = ov_sdp_session_free(copy);
    decoded = ov_value_free(decoded);
    encoded = ov_data_pointer_free(encoded);

    testrun(NULL == ov_sdp_session_to_value(NULL));

    // invalid session
    session->time->start = 1;
    testrun(NULL == ov_sdp_session_to_value(session));

    session = ov_sdp_session_free(session);
    val = ov_value_free(val);
    out = ov_value_free(out);

    return testrun_log_success();
}

#define CHECK_SDP_HEAD                                                         \
    "v=0\r\n"                                                                  \
    "o=- 1 2 IN IP4 127.0.0.1\r\n"                                             \
    "s=-\r\n"                                                                  \
    "t=0 0\r\n"

int check_to_value_repeated_attributes(void) {

    /* Values stayed referenced after they were added to the JSON object,
     * so every later error freed them twice: a=sendrecv given twice. */

    struct {
        const char *attributes;
        bool valid;
    } data[] = {{"a=sendrecv\r\na=sendrecv\r\n", true},
                {"a=x:1\r\na=sendrecv\r\na=sendrecv\r\na=x:2\r\na=x:3\r\n",
                 true},
                // flag and value of one key: was refused, see
                // check_value_flag_and_value_attribute
                {"a=x:1\r\na=y:1\r\na=x\r\na=sendrecv\r\n", true},
                {"a=x\r\na=y:1\r\na=x:1\r\na=sendrecv\r\n", true},
                {"a=x:1\r\na=x:2\r\na=y:1\r\na=x\r\na=sendrecv\r\n",
                 true}};

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        char in[400] = {0};
        int len =
            snprintf(in, sizeof(in), CHECK_SDP_HEAD "%s", data[i].attributes);

        ov_sdp_session *session = ov_sdp_parse(in, len);
        testrun(session);

        ov_value *out = ov_sdp_to_value(session);
        testrun(data[i].valid == (NULL != out));

        if (out) {
            testrun(ov_value_is_null(ov_value_pointer_get(out, "/attributes/sendrecv")));
            out = ov_value_free(out);
        }

        testrun(NULL == ov_sdp_session_free(session));
    }

    return testrun_log_success();
}

#define CHECK_JSON_HEAD                                                        \
    "{\"version\":0,\"name\":\"-\","                                           \
    "\"origin\":{\"name\":\"-\",\"id\":1,\"version\":2,\"connection\":"        \
    "{\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"a\"}}"

#define CHECK_JSON_TIME ",\"time\":[{\"start\":0,\"stop\":0}]"

#define CHECK_JSON_MEDIA                                                       \
    ",\"description\":[{\"type\":\"audio\",\"protocol\":\"RTP/AVP\","          \
    "\"port\":1,\"format\":"

int check_from_value_invalid_lists(void) {

    /* Nodes collected before an invalid element of a list were dropped,
     * and only the first node of a completed repeat or zone list was
     * freed. Reported by LeakSanitizer. */

    const char *data[] = {
        CHECK_JSON_HEAD ",\"email\":[\"a@b\",5]" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD ",\"phone\":[\"+1 2\",\"+1 3\",5]" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":0,\"stop\":0},5]}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":0,\"stop\":0,\"repeat\":"
                        "[{\"1\":\"1 1\"},{\"2\":\"1 1\"},5]}]}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":0,\"stop\":0,\"repeat\":"
                        "[{\"1\":\"1 1\"},{\"2\":\"1 1\"}],\"zone\":5}]}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":0,\"stop\":0,\"repeat\":"
                        "[{\"1\":\"1 1\"},{\"2\":\"1 1\"}],\"zone\":"
                        "[{\"1\":\"1\"},{\"2\":\"1\"},5]}]}",
        CHECK_JSON_HEAD ",\"attributes\":{\"a\":\"1\",\"b\":\"2\",\"c\":5,"
                        "\"d\":\"1\",\"e\":5}" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD ",\"attributes\":{\"a\":[\"x\",5]}" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD CHECK_JSON_TIME CHECK_JSON_MEDIA "[\"0\",\"8\",5]}]}",
        CHECK_JSON_HEAD CHECK_JSON_TIME CHECK_JSON_MEDIA
            "[\"0\"],\"attributes\":{\"a\":\"1\",\"b\":\"2\",\"c\":5,"
            "\"d\":5}}]}"};

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        ov_value *json = ov_value_json_parse(data[i], strlen(data[i]), ov_value_config_default(), NULL);
        testrun(json);

        testrun(NULL == ov_sdp_from_value(json));

        testrun(NULL == ov_value_free(json));
    }

    // the head used above is valid
    const char *valid = CHECK_JSON_HEAD CHECK_JSON_TIME "}";
    ov_value *json = ov_value_json_parse(valid, strlen(valid), ov_value_config_default(), NULL);
    testrun(json);
    ov_sdp_session *session = ov_sdp_from_value(json);
    testrun(session);
    testrun(NULL == ov_sdp_session_free(session));
    testrun(NULL == ov_value_free(json));

    return testrun_log_success();
}

int check_from_value_numbers(void) {

    /* Numbers of a JSON were converted to the integers of a session as
     * they were: version 300 was v=44, port 70000 port 4464, port -1
     * port 65535, a start of -1 t=9223372036854775807 and a bandwidth
     * of "x" 0. */

#define JSON_ORIGIN(id, version)                                               \
    "\"origin\":{\"name\":\"-\",\"id\":" id ",\"version\":" version            \
    ",\"connection\":{\"type\":\"IN\",\"address type\":\"IP4\","               \
    "\"address\":\"a\"}}"

#define JSON_MEDIA(port)                                                       \
    ",\"description\":[{\"type\":\"audio\",\"protocol\":\"RTP/AVP\","          \
    "\"port\":" port ",\"format\":[\"0\"]}]"

#define JSON_MEDIA_2(port)                                                     \
    ",\"description\":[{\"type\":\"audio\",\"protocol\":\"RTP/AVP\","          \
    "\"port\":1,\"port rtcp\":" port ",\"format\":[\"0\"]}]"

    const char *invalid[] = {

        // version of the session
        "{\"version\":300,\"name\":\"-\"," JSON_ORIGIN("1", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":-1,\"name\":\"-\"," JSON_ORIGIN("1", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":0.5,\"name\":\"-\"," JSON_ORIGIN("1", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":\"0\",\"name\":\"-\"," JSON_ORIGIN("1", "2")
            CHECK_JSON_TIME "}",
        // the version of SDP is 0 (RFC 8866 5.1)
        "{\"version\":1,\"name\":\"-\"," JSON_ORIGIN("1", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":255,\"name\":\"-\"," JSON_ORIGIN("1", "2")
            CHECK_JSON_TIME "}",

        // origin
        "{\"version\":0,\"name\":\"-\"," JSON_ORIGIN("-1", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":0,\"name\":\"-\"," JSON_ORIGIN("1", "-2")
            CHECK_JSON_TIME "}",
        "{\"version\":0,\"name\":\"-\"," JSON_ORIGIN("1e30", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":0,\"name\":\"-\"," JSON_ORIGIN("1.5", "2")
            CHECK_JSON_TIME "}",
        // (a string of digits is read as number since numbers above
        // INT64_MAX are written so, see check_value_numbers_exact)
        "{\"version\":0,\"name\":\"-\"," JSON_ORIGIN("\"1x\"", "2")
            CHECK_JSON_TIME "}",
        "{\"version\":0,\"name\":\"-\"," JSON_ORIGIN("1", "18446744073709551616")
            CHECK_JSON_TIME "}",

        // time
        CHECK_JSON_HEAD ",\"time\":[{\"start\":-1,\"stop\":0}]}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":0,\"stop\":-1}]}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":0.5,\"stop\":0}]}",
        CHECK_JSON_HEAD ",\"time\":[{\"start\":1e40,\"stop\":0}]}",

        // bandwidth
        CHECK_JSON_HEAD ",\"bandwidth\":{\"AS\":-5}" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD ",\"bandwidth\":{\"AS\":\"x\"}" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD ",\"bandwidth\":{\"AS\":1.5}" CHECK_JSON_TIME "}",
        CHECK_JSON_HEAD ",\"bandwidth\":{\"AS\":1e30}" CHECK_JSON_TIME "}",

        // ports
        CHECK_JSON_HEAD CHECK_JSON_TIME JSON_MEDIA("70000") "}",
        CHECK_JSON_HEAD CHECK_JSON_TIME JSON_MEDIA("65536") "}",
        CHECK_JSON_HEAD CHECK_JSON_TIME JSON_MEDIA("-1") "}",
        CHECK_JSON_HEAD CHECK_JSON_TIME JSON_MEDIA("1.5") "}",
        CHECK_JSON_HEAD CHECK_JSON_TIME JSON_MEDIA_2("70000") "}",
        CHECK_JSON_HEAD CHECK_JSON_TIME JSON_MEDIA_2("-1") "}",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        ov_value *json =
            ov_value_json_parse(invalid[i], strlen(invalid[i]), ov_value_config_default(), NULL);

        if (!json) {
            fprintf(stderr, "no JSON: %s\n", invalid[i]);
            testrun(false);
        }

        ov_sdp_session *session = ov_sdp_from_value(json);

        if (session) {
            fprintf(stderr, "session of: %s\n", invalid[i]);
            testrun(false);
        }

        testrun(NULL == ov_value_free(json));
    }

    // ... and the values at the limits
    const char *valid =
        "{\"version\":0,\"name\":\"-\","
        JSON_ORIGIN("9007199254740992", "0")
        ",\"bandwidth\":{\"AS\":64}"
        ",\"time\":[{\"start\":3724394400,\"stop\":3724398000}]"
        JSON_MEDIA("65535") "}";

    ov_value *json = ov_value_json_parse(valid, strlen(valid), ov_value_config_default(), NULL);
    testrun(json);

    ov_sdp_session *session = ov_sdp_from_value(json);
    testrun(session);

    testrun(0 == session->version);
    testrun(9007199254740992ULL == session->origin.id);
    testrun(0 == session->origin.version);
    testrun(session->time);
    testrun(3724394400ULL == session->time->start);
    testrun(3724398000ULL == session->time->stop);
    testrun(session->description);
    testrun(65535 == session->description->media.port);
    testrun(0 == session->description->media.port2);

    char *string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(strstr(string, "b=AS:64\r\n"));
    testrun(strstr(string, "t=3724394400 3724398000\r\n"));
    testrun(strstr(string, "m=audio 65535 RTP/AVP 0\r\n"));
    string = ov_data_pointer_free(string);

    testrun(NULL == ov_sdp_session_free(session));
    testrun(NULL == ov_value_free(json));

#undef JSON_ORIGIN
#undef JSON_MEDIA
#undef JSON_MEDIA_2

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

#define CHECK_FULL_JSON                                                        \
    "{\"version\":0,\"name\":\"SDP Seminar\","                                 \
    "\"origin\":{\"name\":\"jdoe\",\"id\":2890844526,"                         \
    "\"version\":2890842807,\"connection\":{\"type\":\"IN\","                  \
    "\"address type\":\"IP4\",\"address\":\"10.47.16.5\"}},"                   \
    "\"info\":\"some info\",\"uri\":\"http://openvocs.org\","                  \
    "\"key\":\"clear:x\","                                                     \
    "\"connection\":{\"type\":\"IN\",\"address type\":\"IP6\","                \
    "\"address\":\"::1\"},"                                                    \
    "\"email\":[\"a@b.c\",\"d@e.f\"],\"phone\":[\"+1 617 555-6011\"],"         \
    "\"bandwidth\":{\"AS\":64},"                                               \
    "\"time\":[{\"start\":0,\"stop\":0,\"repeat\":[{\"7d\":\"1h 0 25h\"}]},"   \
    "{\"start\":2873397496,\"stop\":2873404696,"                               \
    "\"zone\":[{\"2882844526\":\"-1h\"}]}],"                                   \
    "\"attributes\":{\"recvonly\":null,\"tool\":\"ov\","                       \
    "\"group\":[\"a\",\"b\"]},"                                                \
    "\"description\":[{\"type\":\"audio\",\"protocol\":\"RTP/AVP\","           \
    "\"port\":49170,\"port rtcp\":2,\"format\":[\"0\",\"8\"],"                 \
    "\"info\":\"title\",\"key\":\"prompt\","                                   \
    "\"connection\":[{\"type\":\"IN\",\"address type\":\"IP4\","               \
    "\"address\":\"1.2.3.4\"},{\"type\":\"IN\",\"address type\":\"IP4\","      \
    "\"address\":\"5.6.7.8\"}],"                                               \
    "\"bandwidth\":{\"CT\":128},"                                              \
    "\"attributes\":{\"sendonly\":null,\"rtpmap\":\"0 PCMU/8000\"}},"          \
    "{\"type\":\"video\",\"protocol\":\"udp\",\"port\":9,"                     \
    "\"format\":[\"99\"]}]}"

#define CHECK_FULL_SDP                                                         \
    "v=0\r\n"                                                                  \
    "o=jdoe 2890844526 2890842807 IN IP4 10.47.16.5\r\n"                       \
    "s=SDP Seminar\r\n"                                                        \
    "i=some info\r\n"                                                          \
    "u=http://openvocs.org\r\n"                                                \
    "e=a@b.c\r\n"                                                              \
    "e=d@e.f\r\n"                                                              \
    "p=+1 617 555-6011\r\n"                                                    \
    "c=IN IP6 ::1\r\n"                                                         \
    "b=AS:64\r\n"                                                              \
    "t=0 0\r\n"                                                                \
    "r=7d 1h 0 25h\r\n"                                                        \
    "t=2873397496 2873404696\r\n"                                              \
    "z=2882844526 -1h\r\n"                                                     \
    "k=clear:x\r\n"                                                            \
    "a=recvonly\r\n"                                                           \
    "a=tool:ov\r\n"                                                            \
    "a=group:a\r\n"                                                            \
    "a=group:b\r\n"                                                            \
    "m=audio 49170/2 RTP/AVP 0 8\r\n"                                          \
    "i=title\r\n"                                                              \
    "c=IN IP4 1.2.3.4\r\n"                                                     \
    "c=IN IP4 5.6.7.8\r\n"                                                     \
    "b=CT:128\r\n"                                                             \
    "k=prompt\r\n"                                                             \
    "a=sendonly\r\n"                                                           \
    "a=rtpmap:0 PCMU/8000\r\n"                                                 \
    "m=video 9 udp 99\r\n"

/*----------------------------------------------------------------------------*/

/* The session of CHECK_FULL_JSON with one part of the JSON replaced. */
static ov_sdp_session *session_of_changed_json(const char *part,
                                               const char *replacement,
                                               bool *json_ok) {

    const char *full = CHECK_FULL_JSON;
    char buffer[2048] = {0};

    *json_ok = false;

    const char *at = strstr(full, part);
    if (!at)
        return NULL;

    int len = snprintf(buffer, sizeof(buffer), "%.*s%s%s", (int)(at - full),
                       full, replacement, at + strlen(part));

    if ((len <= 0) || ((size_t)len >= sizeof(buffer)))
        return NULL;

    ov_value *json = ov_value_json_decode(buffer);
    if (!json)
        return NULL;

    *json_ok = true;

    ov_sdp_session *session = ov_sdp_from_value(json);
    ov_value_free(json);
    return session;
}

/*----------------------------------------------------------------------------*/

int check_from_value_full(void) {

    ov_value *json = ov_value_json_decode(CHECK_FULL_JSON);
    testrun(json);

    ov_sdp_session *session = ov_sdp_from_value(json);
    testrun(session);

    char *string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, CHECK_FULL_SDP));
    string = ov_data_pointer_free(string);

    testrun(0 == session->version);
    testrun(2890844526 == session->origin.id);
    testrun(2890842807 == session->origin.version);
    testrun(49170 == session->description->media.port);
    testrun(2 == session->description->media.port2);
    testrun(128 == (intptr_t)ov_dict_get(session->description->bandwidth, "CT"));

    // ... and back again: the same content
    ov_value *back = ov_sdp_to_value(session);
    testrun(back);
    testrun(ov_value_equals(json, back));
    back = ov_value_free(back);

    session = ov_sdp_session_free(session);
    json = ov_value_free(json);

    testrun(NULL == ov_sdp_from_value(NULL));

    json = ov_value_json_decode("[" CHECK_FULL_JSON "]");
    testrun(json);
    testrun(NULL == ov_sdp_from_value(json));
    json = ov_value_free(json);

    json = ov_value_string(CHECK_FULL_SDP);
    testrun(json);
    testrun(NULL == ov_sdp_from_value(json));
    json = ov_value_free(json);

    /* Changes the session is still valid with. */

    struct {
        const char *part;
        const char *replacement;
        const char *sdp_part;
        const char *sdp_replacement;
    } valid[] = {
        // the version is optional
        {"\"version\":0,", "", "", ""},
        {"\"port rtcp\":2,", "", "49170/2", "49170"},
        {"\"port rtcp\":2,", "\"port rtcp\":0,", "49170/2", "49170"},
        {"\"port rtcp\":2,", "\"port rtcp\":65535,", "49170/2", "49170/65535"},
        {"\"port\":49170,", "\"port\":0,", "49170/2", "0/2"},
        {"\"port\":9,", "\"port\":65535,", "video 9", "video 65535"},
        {"\"id\":2890844526,", "\"id\":0,", "jdoe 2890844526", "jdoe 0"},
        {"\"AS\":64", "\"AS\":0", "b=AS:64", "b=AS:0"},
        {"\"tool\":\"ov\"", "\"tool\":null", "a=tool:ov", "a=tool"},
        {"\"tool\":\"ov\"", "\"tool\":[\"ov\"]", "a=tool:ov", "a=tool:ov"},
        {"\"rtpmap\":\"0 PCMU/8000\"", "\"rtpmap\":[\"0 PCMU/8000\",\"8 PCMA/8000\"]",
         "a=rtpmap:0 PCMU/8000\r\n",
         "a=rtpmap:0 PCMU/8000\r\na=rtpmap:8 PCMA/8000\r\n"},
        {"\"info\":\"some info\",", "", "i=some info\r\n", ""},
        {"\"uri\":\"http://openvocs.org\",", "", "u=http://openvocs.org\r\n", ""},
        {"\"key\":\"clear:x\",", "", "k=clear:x\r\n", ""},
        {"\"email\":[\"a@b.c\",\"d@e.f\"],", "", "e=a@b.c\r\ne=d@e.f\r\n", ""},
        {"\"phone\":[\"+1 617 555-6011\"],", "", "p=+1 617 555-6011\r\n", ""},
        {"\"bandwidth\":{\"AS\":64},", "", "b=AS:64\r\n", ""},
        {"\"bandwidth\":{\"CT\":128},", "", "b=CT:128\r\n", ""},
        {",\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "", "r=7d 1h 0 25h\r\n", ""},
        {",\"zone\":[{\"2882844526\":\"-1h\"}]", "", "z=2882844526 -1h\r\n", ""},
        {"\"info\":\"title\",", "", "i=title\r\n", ""},
        {"\"key\":\"prompt\",", "", "k=prompt\r\n", ""},
    };

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        bool json_ok = false;

        session =
            session_of_changed_json(valid[i].part, valid[i].replacement, &json_ok);
        testrun(json_ok);
        testrun(session);

        char expect[2048] = {0};
        const char *sdp = CHECK_FULL_SDP;
        const char *at = strstr(sdp, valid[i].sdp_part);
        testrun(at);

        int len = snprintf(expect, sizeof(expect), "%.*s%s%s", (int)(at - sdp),
                           sdp, valid[i].sdp_replacement,
                           at + strlen(valid[i].sdp_part));
        testrun((0 < len) && ((size_t)len < sizeof(expect)));

        string = ov_sdp_stringify(session, false);
        testrun(string);
        testrun(0 == strcmp(string, expect));
        string = ov_data_pointer_free(string);

        session = ov_sdp_session_free(session);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_from_value_rejected(void) {

    /* One part of a valid JSON replaced with something, a session cannot be
     * created with. */

    struct {
        const char *part;
        const char *replacement;
    } invalid[] = {

        /* version */
        {"\"version\":0,", "\"version\":256,"},
        {"\"version\":0,", "\"version\":-1,"},
        {"\"version\":0,", "\"version\":0.5,"},
        {"\"version\":0,", "\"version\":\"0\","},
        {"\"version\":0,", "\"version\":null,"},

        /* name */
        {"\"name\":\"SDP Seminar\",", ""},
        {"\"name\":\"SDP Seminar\",", "\"name\":5,"},
        {"\"name\":\"SDP Seminar\",", "\"name\":\"SDP\\rSeminar\","},

        /* origin */
        {"\"origin\":{", "\"origi\":{"},
        {"\"name\":\"jdoe\",", ""},
        {"\"name\":\"jdoe\",", "\"name\":5,"},
        {"\"name\":\"jdoe\",", "\"name\":\"j doe\","},
        {"\"id\":2890844526,", ""},
        // a string of digits is a number, see check_value_numbers_exact
        {"\"id\":2890844526,", "\"id\":\"2890844526x\","},
        {"\"id\":2890844526,", "\"id\":-1,"},
        {"\"id\":2890844526,", "\"id\":1.5,"},
        {"\"id\":2890844526,", "\"id\":1e30,"},
        {"\"version\":2890842807,", ""},
        {"\"version\":2890842807,", "\"version\":true,"},
        {"\"version\":2890842807,", "\"version\":-0.5,"},
        {"\"version\":2890842807,", "\"version\":18446744073709551616,"},
        {"\"version\":2890842807,\"connection\":{", "\"version\":2890842807,\"x\":{"},
        {"\"connection\":{\"type\":\"IN\",\"address type\":\"IP4\","
         "\"address\":\"10.47.16.5\"}",
         "\"connection\":null"},
        {"\"connection\":{\"type\":\"IN\",\"address type\":\"IP4\","
         "\"address\":\"10.47.16.5\"}",
         "\"connection\":\"IN IP4 10.47.16.5\""},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"address type\":\"IP4\",\"address\":\"10.47.16.5\""},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"type\":\"IN\",\"address\":\"10.47.16.5\""},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"type\":\"IN\",\"address type\":\"IP4\""},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"type\":5,\"address type\":\"IP4\",\"address\":\"10.47.16.5\""},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"type\":\"IN\",\"address type\":5,\"address\":\"10.47.16.5\""},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"type\":\"IN\",\"address type\":\"IP4\",\"address\":5"},
        {"\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47.16.5\"",
         "\"type\":\"IN\",\"address type\":\"IP4\",\"address\":\"10.47 16.5\""},

        /* info, uri, key */
        {"\"info\":\"some info\"", "\"info\":[\"some info\"]"},
        {"\"info\":\"some info\"", "\"info\":\"some\\ninfo\""},
        {"\"uri\":\"http://openvocs.org\"", "\"uri\":{}"},
        {"\"uri\":\"http://openvocs.org\"", "\"uri\":\"http://open vocs.org\""},
        {"\"key\":\"clear:x\"", "\"key\":5"},
        {"\"key\":\"clear:x\"", "\"key\":\"clear\""},

        /* connection of the session */
        {"\"connection\":{\"type\":\"IN\",\"address type\":\"IP6\","
         "\"address\":\"::1\"}",
         "\"connection\":5"},
        {"\"connection\":{\"type\":\"IN\",\"address type\":\"IP6\","
         "\"address\":\"::1\"}",
         "\"connection\":[]"},
        {"\"type\":\"IN\",\"address type\":\"IP6\"", "\"address type\":\"IP6\""},
        {"\"address type\":\"IP6\",", ""},
        {",\"address\":\"::1\"", ""},
        {",\"address\":\"::1\"", ",\"address\":\": :1\""},

        /* email, phone */
        {"\"email\":[\"a@b.c\",\"d@e.f\"]", "\"email\":\"a@b.c\""},
        {"\"email\":[\"a@b.c\",\"d@e.f\"]", "\"email\":{\"a\":\"a@b.c\"}"},
        {"\"email\":[\"a@b.c\",\"d@e.f\"]", "\"email\":[\"a@b.c\",null]"},
        {"\"email\":[\"a@b.c\",\"d@e.f\"]", "\"email\":[\"a@b.c\",[\"d@e.f\"]]"},
        {"\"email\":[\"a@b.c\",\"d@e.f\"]", "\"email\":[\"a@b.c\",\"d e f\"]"},
        {"\"phone\":[\"+1 617 555-6011\"]", "\"phone\":5"},
        {"\"phone\":[\"+1 617 555-6011\"]", "\"phone\":[true]"},
        {"\"phone\":[\"+1 617 555-6011\"]", "\"phone\":[\"phone\"]"},

        /* bandwidth */
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":64"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":[64]"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":{\"AS\":\"64\"}"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":{\"AS\":-64}"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":{\"AS\":6.4}"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":{\"AS\":1e30}"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":{\"AS\":64,\"CT\":null}"},
        {"\"bandwidth\":{\"AS\":64}", "\"bandwidth\":{\"A S\":64}"},

        /* time */
        {"\"time\":[", "\"times\":["},
        {"\"start\":0,", ""},
        {"\"start\":0,", "\"start\":\"0 \","},
        {"\"start\":0,", "\"start\":-1,"},
        {"\"start\":0,", "\"start\":0.5,"},
        {"\"start\":0,", "\"start\":1,"},
        {"\"stop\":0,", ""},
        {"\"stop\":0,", "\"stop\":null,"},
        {"\"stop\":0,", "\"stop\":-1,"},
        {"\"stop\":0,", "\"stop\":1e30,"},
        {"\"stop\":2873404696,", "\"stop\":287340469.5,"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":{\"7d\":\"1h 0 25h\"}"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[\"7d 1h 0 25h\"]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[{\"7d\":5}]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[{\"7d\":[]}]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[{\"7d\":{}}]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[{\"7d\":null}]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[{\"7d\":\"1h\"}]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]", "\"repeat\":[{\"7x\":\"1h 0\"}]"},
        {"\"repeat\":[{\"7d\":\"1h 0 25h\"}]",
         "\"repeat\":[{\"7d\":\"1h 0 25h\"},{\"1d\":[\"1h 0\",5]}]"},
        {"\"zone\":[{\"2882844526\":\"-1h\"}]", "\"zone\":{\"2882844526\":\"-1h\"}"},
        {"\"zone\":[{\"2882844526\":\"-1h\"}]", "\"zone\":[[\"2882844526\",\"-1h\"]]"},
        {"\"zone\":[{\"2882844526\":\"-1h\"}]", "\"zone\":[{\"2882844526\":-1}]"},
        {"\"zone\":[{\"2882844526\":\"-1h\"}]", "\"zone\":[{\"2882844526\":null}]"},
        {"\"zone\":[{\"2882844526\":\"-1h\"}]", "\"zone\":[{\"288284452\":\"-1h\"}]"},
        {"\"zone\":[{\"2882844526\":\"-1h\"}]", "\"zone\":[{\"2882844526\":\"-1x\"}]"},
        // zone of a time, which is not the last one
        {",\"repeat\":[{\"7d\":\"1h 0 25h\"}]", ",\"zone\":[{\"2882844526\":\"-1h\"}]"},

        /* attributes */
        {"\"attributes\":{\"recvonly\":null", "\"attributes\":{\"recvonly\":5"},
        {"\"attributes\":{\"recvonly\":null", "\"attributes\":{\"recvonly\":{}"},
        {"\"attributes\":{\"recvonly\":null", "\"attributes\":{\"recvonly\":[]"},
        {"\"attributes\":{\"recvonly\":null", "\"attributes\":{\"recv only\":null"},
        {"\"tool\":\"ov\"", "\"tool\":\"o\\r\\nv\""},
        // (null within the array: the key as flag, see
        // check_value_flag_and_value_attribute)
        {"\"group\":[\"a\",\"b\"]", "\"group\":[\"a\",5]"},
        {"\"group\":[\"a\",\"b\"]", "\"group\":[\"a\",[\"b\"]]"},
        {"\"attributes\":{\"recvonly\":null,\"tool\":\"ov\",\"group\":[\"a\",\"b\"]}",
         "\"attributes\":[\"recvonly\"]"},
        {"\"attributes\":{\"recvonly\":null,\"tool\":\"ov\",\"group\":[\"a\",\"b\"]}",
         "\"attributes\":\"recvonly\""},

        /* description */
        {"\"description\":[{\"type\":\"audio\"", "\"description\":[5,{\"type\":\"audio\""},
        {"\"type\":\"audio\",", ""},
        {"\"type\":\"audio\",", "\"type\":5,"},
        {"\"type\":\"audio\",", "\"type\":\"au dio\","},
        {"\"protocol\":\"RTP/AVP\",", ""},
        {"\"protocol\":\"RTP/AVP\",", "\"protocol\":null,"},
        {"\"protocol\":\"RTP/AVP\",", "\"protocol\":\"RTP AVP\","},
        {"\"port\":49170,", ""},
        {"\"port\":49170,", "\"port\":65536,"},
        {"\"port\":49170,", "\"port\":-1,"},
        {"\"port\":49170,", "\"port\":4917.5,"},
        {"\"port\":49170,", "\"port\":\"49170\","},
        {"\"port rtcp\":2,", "\"port rtcp\":65536,"},
        {"\"port rtcp\":2,", "\"port rtcp\":-2,"},
        {"\"port rtcp\":2,", "\"port rtcp\":\"2\","},
        {"\"port rtcp\":2,", "\"port rtcp\":null,"},
        {"\"format\":[\"0\",\"8\"],", ""},
        {"\"format\":[\"0\",\"8\"],", "\"format\":[],"},
        {"\"format\":[\"0\",\"8\"],", "\"format\":\"0 8\","},
        {"\"format\":[\"0\",\"8\"],", "\"format\":{\"0\":\"8\"},"},
        {"\"format\":[\"0\",\"8\"],", "\"format\":[\"0\",8],"},
        {"\"format\":[\"0\",\"8\"],", "\"format\":[\"0\",\"8 9\"],"},
        {"\"info\":\"title\"", "\"info\":5"},
        {"\"info\":\"title\"", "\"info\":null"},
        {"\"info\":\"title\"", "\"info\":\"ti\\rtle\""},
        {"\"key\":\"prompt\"", "\"key\":[]"},
        {"\"key\":\"prompt\"", "\"key\":\"promp\""},
        {"\"connection\":[{\"type\":\"IN\",\"address type\":\"IP4\","
         "\"address\":\"1.2.3.4\"},",
         "\"connection\":[5,"},
        {"\"connection\":[{\"type\":\"IN\",\"address type\":\"IP4\","
         "\"address\":\"1.2.3.4\"},",
         "\"connection\":[{\"type\":\"IN\",\"address type\":\"IP4\"},"},
        {"\"connection\":[{\"type\":\"IN\",\"address type\":\"IP4\","
         "\"address\":\"1.2.3.4\"},",
         "\"connection\":[{\"address type\":\"IP4\",\"address\":\"1.2.3.4\"},"},
        {"\"address\":\"5.6.7.8\"}]", "\"address\":5}]"},
        {"\"address\":\"5.6.7.8\"}]", "\"address\":\"5.6.7.8\"},null]"},
        {"\"address type\":\"IP4\",\"address\":\"5.6.7.8\"", "\"address\":\"5.6.7.8\""},
        {"\"bandwidth\":{\"CT\":128}", "\"bandwidth\":128"},
        {"\"bandwidth\":{\"CT\":128}", "\"bandwidth\":{\"CT\":\"128\"}"},
        {"\"bandwidth\":{\"CT\":128}", "\"bandwidth\":{\"CT\":-128}"},
        {"\"attributes\":{\"sendonly\":null", "\"attributes\":{\"sendonly\":5"},
        {"\"attributes\":{\"sendonly\":null", "\"attributes\":{\"send only\":null"},
        {"\"attributes\":{\"sendonly\":null,\"rtpmap\":\"0 PCMU/8000\"}",
         "\"attributes\":5"},
        {"{\"type\":\"video\",\"protocol\":\"udp\",\"port\":9,\"format\":[\"99\"]}",
         "{\"type\":\"video\",\"protocol\":\"udp\",\"port\":9}"},
        {"{\"type\":\"video\",\"protocol\":\"udp\",\"port\":9,\"format\":[\"99\"]}",
         "\"video 9 udp 99\""},
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        bool json_ok = false;

        ov_sdp_session *session = session_of_changed_json(
            invalid[i].part, invalid[i].replacement, &json_ok);

        // the change is some valid JSON
        testrun(json_ok);

        if (session) {
            testrun_log_failure("item %zu accepted: %s -> %s", i,
                                invalid[i].part, invalid[i].replacement);
            session = ov_sdp_session_free(session);
        }

        testrun(NULL == session);
    }

    /* description and time are lists */

    const char *data[] = {
        CHECK_JSON_HEAD ",\"time\":5}",
        CHECK_JSON_HEAD ",\"time\":{\"start\":0,\"stop\":0}}",
        CHECK_JSON_HEAD ",\"time\":[]}",
        CHECK_JSON_HEAD ",\"time\":[[0,0]]}",
        CHECK_JSON_HEAD ",\"time\":[null]}",
        CHECK_JSON_HEAD CHECK_JSON_TIME ",\"description\":5}",
        CHECK_JSON_HEAD CHECK_JSON_TIME ",\"description\":{}}",
        CHECK_JSON_HEAD CHECK_JSON_TIME ",\"description\":[]}",
        CHECK_JSON_HEAD CHECK_JSON_TIME ",\"description\":[null]}",
        CHECK_JSON_HEAD CHECK_JSON_TIME ",\"description\":[[]]}",
        CHECK_JSON_HEAD CHECK_JSON_TIME CHECK_JSON_MEDIA
            "[\"0\"],\"connection\":[]}]}",
        CHECK_JSON_HEAD CHECK_JSON_TIME CHECK_JSON_MEDIA
            "[\"0\"],\"connection\":{\"type\":\"IN\",\"address type\":\"IP4\","
            "\"address\":\"1.2.3.4\"}}]}",
    };

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        ov_value *json = ov_value_json_decode(data[i]);
        testrun(json);
        testrun(NULL == ov_sdp_from_value(json));
        testrun(NULL == ov_value_free(json));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_value_helper_functions(void) {

    ov_value *value = NULL;

    /* Nothing set is null. */

    value = connection_create(NULL);
    testrun(ov_value_is_null(value));
    value = ov_value_free(value);

    value = list_array_create(NULL);
    testrun(ov_value_is_null(value));
    value = ov_value_free(value);

    value = bandwidth_create(NULL);
    testrun(ov_value_is_null(value));
    value = ov_value_free(value);

    value = attributes_create(NULL);
    testrun(ov_value_is_null(value));
    value = ov_value_free(value);

    value = description_create(NULL);
    testrun(ov_value_is_null(value));
    value = ov_value_free(value);

    testrun(NULL == origin_create(NULL));
    testrun(NULL == ov_sdp_to_value(NULL));
    testrun(NULL == ov_sdp_session_to_value(NULL));

    /* no time, an empty list */

    value = time_create(NULL);
    testrun(ov_value_is_array(value));
    testrun(0 == ov_value_array_count(value));
    value = ov_value_free(value);

    /* repeat and zone need key and value */

    ov_sdp_list repeat = {.key = "7d", .value = "1h 0"};
    ov_sdp_list zone = {.key = "2882844526", .value = "-1h"};
    ov_sdp_time time = {.repeat = &repeat, .zone = &zone};

    value = time_create(&time);
    testrun(value);
    char *string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, "[{\"start\":0,\"stop\":0,"
                                "\"repeat\":[{\"7d\":\"1h 0\"}],"
                                "\"zone\":[{\"2882844526\":\"-1h\"}]}]"));
    string = ov_data_pointer_free(string);
    value = ov_value_free(value);

    // ... an entry without one of them is left out
    const char *without_repeat = "[{\"start\":0,\"stop\":0,\"repeat\":[],"
                                 "\"zone\":[{\"2882844526\":\"-1h\"}]}]";
    const char *without_zone = "[{\"start\":0,\"stop\":0,"
                               "\"repeat\":[{\"7d\":\"1h 0\"}],"
                               "\"zone\":[]}]";

    repeat.key = NULL;
    value = time_create(&time);
    string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, without_repeat));
    string = ov_data_pointer_free(string);
    value = ov_value_free(value);

    repeat.key = "7d";
    repeat.value = NULL;
    value = time_create(&time);
    string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, without_repeat));
    string = ov_data_pointer_free(string);
    value = ov_value_free(value);

    repeat.value = "1h 0";
    zone.key = NULL;
    value = time_create(&time);
    string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, without_zone));
    string = ov_data_pointer_free(string);
    value = ov_value_free(value);

    zone.key = "2882844526";
    zone.value = NULL;
    value = time_create(&time);
    string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, without_zone));
    string = ov_data_pointer_free(string);
    value = ov_value_free(value);
    zone.value = "-1h";

    /* attributes: the values of a key repeated are a list, nodes without a
     * key are ignored */

    ov_sdp_list a1 = {.key = "one"};
    ov_sdp_list a2 = {.key = NULL, .value = "ignored"};
    ov_sdp_list a3 = {.key = "two", .value = "2"};
    ov_sdp_list a4 = {.key = "two", .value = "3"};
    ov_sdp_list a5 = {.key = "two", .value = "4"};
    ov_sdp_list a6 = {.key = "one"};
    a1.node.next = &a2.node;
    a2.node.next = &a3.node;
    a3.node.next = &a4.node;
    a4.node.next = &a5.node;
    a5.node.next = &a6.node;

    value = attributes_create(&a1);
    testrun(value);
    string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, "{\"one\":null,\"two\":[\"2\",\"3\",\"4\"]}"));
    string = ov_data_pointer_free(string);
    value = ov_value_free(value);

    /* a description without formats */

    ov_sdp_description description = {
        .media.name = "audio", .media.protocol = "udp", .media.port = 9};

    value = description_create(&description);
    testrun(value);
    testrun(1 == ov_value_array_count(value));
    ov_value *format = ov_value_pointer_get(value, "/0/format");
    testrun(format);
    testrun(!ov_value_is_string(format));
    testrun(NULL == ov_value_pointer_get(value, "/0/port rtcp"));
    testrun(9 == ov_value_get_number(ov_value_pointer_get(value, "/0/port")));
    value = ov_value_free(value);

    /* callbacks */

    testrun(add_bandwidth_item(NULL, (void *)1, NULL));
    testrun(!add_bandwidth_item("AS", (void *)1, NULL));

    void *head = NULL;
    void *tail = NULL;
    ov_sdp_list n1 = {0};
    ov_sdp_list n2 = {0};

    testrun(!sdp_value_node_append(NULL, &tail, &n1));
    testrun(!sdp_value_node_append(&head, NULL, &n1));
    testrun(!sdp_value_node_append(&head, &tail, NULL));
    testrun(NULL == head);
    testrun(sdp_value_node_append(&head, &tail, &n1));
    testrun(head == &n1);
    testrun(tail == &n1);
    testrun(sdp_value_node_append(&head, &tail, &n2));
    testrun(head == &n1);
    testrun(tail == &n2);
    testrun(ov_node_next(&n1) == &n2);
    testrun(ov_node_prev(&n2) == &n1);
    testrun(NULL == ov_node_next(&n2));

    uint64_t number = 7;
    ov_value *nbr = ov_value_number(255);
    testrun(json_unsigned(nbr, 255, &number));
    testrun(255 == number);
    number = 7;
    testrun(!json_unsigned(nbr, 254, &number));
    testrun(7 == number);
    testrun(!json_unsigned(NULL, 255, &number));
    nbr = ov_value_free(nbr);

    nbr = ov_value_string("255");
    testrun(!json_unsigned(nbr, 255, &number));
    testrun(7 == number);
    nbr = ov_value_free(nbr);

    testrun(!json_parse_connection(NULL, NULL));

    ov_sdp_session session = {0};
    testrun(!json_parse_origin(NULL, &session));
    nbr = ov_value_object();
    testrun(!json_parse_origin(nbr, NULL));
    testrun(!json_parse_origin(nbr, &session));
    nbr = ov_value_free(nbr);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_session_string_values(void) {

    const char *plain = "v=0\r\n"
                        "o=- 1 2 IN IP4 1.2.3.4\r\n"
                        "s=x\r\n"
                        "t=0 0\r\n";

    struct {
        const char *json;
        bool valid;
    } data[] = {
        // plain line ends
        {"\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\nt=0 0\\r\\n\"", true},
        // ... without the last one
        {"\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\nt=0 0\"", true},
        // escaped line ends
        {"\"v=0\\\\r\\\\no=- 1 2 IN IP4 1.2.3.4\\\\r\\\\ns=x\\\\r\\\\n"
         "t=0 0\\\\r\\\\n\"",
         true},
        // ... without the last one
        {"\"v=0\\\\r\\\\no=- 1 2 IN IP4 1.2.3.4\\\\r\\\\ns=x\\\\r\\\\nt=0 0\"",
         true},
        // bare LF, as ov_sdp_parse takes them, with and without the last
        {"\"v=0\\no=- 1 2 IN IP4 1.2.3.4\\ns=x\\nt=0 0\\n\"", true},
        {"\"v=0\\no=- 1 2 IN IP4 1.2.3.4\\ns=x\\nt=0 0\"", true},
        // escaped ones and a plain last one
        {"\"v=0\\\\r\\\\no=- 1 2 IN IP4 1.2.3.4\\\\r\\\\ns=x\\\\r\\\\n"
         "t=0 0\\r\\n\"",
         true},
        // as part of an object
        {"{\"sdp\":\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\n"
         "t=0 0\\r\\n\"}",
         true},
        {"{\"type\":\"offer\",\"sdp\":\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\n"
         "s=x\\r\\nt=0 0\"}",
         true},
        // no string
        {"5", false},
        {"null", false},
        {"[\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\nt=0 0\\r\\n\"]",
         false},
        {"{\"sdp\":5}", false},
        {"{\"sdp\":null}", false},
        {"{\"sdp\":{\"sdp\":\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\n"
         "t=0 0\\r\\n\"}}",
         false},
        {"{\"type\":\"offer\"}", false},
        // no SDP
        {"\"\"", false},
        {"\"\\r\\n\"", false},
        {"\"v=0\"", false},
        {"\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\n\"", false},
        {"\"v=256\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\nt=0 0\\r\\n\"", false},
        {"\"v=-1\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\nt=0 0\\r\\n\"", false},
        {"{\"sdp\":\"v=0\\r\\no=- 1 2 IN IP4 1.2.3.4\\r\\ns=x\\r\\nt=0\"}", false},
    };

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        ov_value *json = ov_value_json_decode(data[i].json);
        testrun(json);

        ov_sdp_session *session = ov_sdp_session_from_value(json);

        if (data[i].valid) {

            testrun(session);

            char *string = ov_sdp_stringify(session, false);
            testrun(string);
            testrun(0 == strcmp(string, plain));
            string = ov_data_pointer_free(string);

            // the value of the session is the first one of the list
            ov_value *out = ov_sdp_session_to_value(session);
            testrun(ov_value_is_string(out));
            testrun(0 == strcmp(plain, ov_value_get_string(out)));

            string = ov_value_json_encode(out);
            testrun(string);
            testrun(0 == strcmp(string, data[0].json));
            string = ov_data_pointer_free(string);
            out = ov_value_free(out);

        } else {
            testrun(NULL == session);
        }

        session = ov_sdp_session_free(session);
        testrun(NULL == ov_value_free(json));
    }

    testrun(NULL == ov_sdp_session_from_value(NULL));

    // a session which cannot be written has no value
    ov_sdp_session *session = ov_sdp_parse(plain, strlen(plain));
    testrun(session);
    const char *name = session->name;
    session->name = "x\r\ny";
    testrun(NULL == ov_sdp_session_to_value(session));
    session->name = name;
    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_value_numbers_exact(void) {

    /* The id and version of o= and the times of t= are numbers of 64 bit.
     * They were written as double: above 2^53 a neighbour came back from
     * the JSON, 9007199254740993 as 9007199254740992 and UINT64_MAX not
     * at all. */

    const uint64_t numbers[] = {9007199254740991ULL,  // 2^53 - 1
                                9007199254740992ULL,  // 2^53
                                9007199254740993ULL,  // 2^53 + 1
                                (uint64_t)INT64_MAX - 1,
                                (uint64_t)INT64_MAX,
                                (uint64_t)INT64_MAX + 1,
                                UINT64_MAX - 1,
                                UINT64_MAX};

    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {

        const uint64_t n = numbers[i];

        char in[400] = {0};
        int len = snprintf(in, sizeof(in),
                           "v=0\r\no=- %" PRIu64 " %" PRIu64
                           " IN IP4 127.0.0.1\r\ns=-\r\nt=%" PRIu64 " %" PRIu64
                           "\r\n",
                           n, (uint64_t)(n - 1), (uint64_t)(n - 2),
                           (uint64_t)(n - 3));
        testrun((len > 0) && ((size_t)len < sizeof(in)));

        ov_sdp_session *session = ov_sdp_parse(in, (size_t)len);
        testrun(session);
        testrun(n == session->origin.id);

        ov_value *value = ov_sdp_to_value(session);
        testrun(value);

        // the value itself ...
        ov_sdp_session *direct = ov_sdp_from_value(value);
        testrun(direct);
        testrun(n == direct->origin.id);
        testrun(n - 1 == direct->origin.version);
        testrun(direct->time);
        testrun(n - 2 == direct->time->start);
        testrun(n - 3 == direct->time->stop);
        testrun(NULL == ov_sdp_session_free(direct));

        // ... and what is left of it after it was text
        char *text = ov_value_json_encode(value);
        testrun(text);

        ov_value *decoded = ov_value_json_parse(
            text, strlen(text), ov_value_config_default(), NULL);
        testrun(decoded);

        ov_sdp_session *again = ov_sdp_from_value(decoded);
        testrun(again);
        testrun(n == again->origin.id);
        testrun(n - 1 == again->origin.version);
        testrun(again->time);
        testrun(n - 2 == again->time->start);
        testrun(n - 3 == again->time->stop);

        char *string = ov_sdp_stringify(again, false);
        testrun(string);
        testrun(0 == strcmp(string, in));
        string = ov_data_pointer_free(string);

        text = ov_data_pointer_free(text);
        testrun(NULL == ov_sdp_session_free(again));
        testrun(NULL == ov_sdp_session_free(session));
        testrun(NULL == ov_value_free(decoded));
        testrun(NULL == ov_value_free(value));
    }

    /* A number above INT64_MAX is a string of digits in the value. Both
     * are read, a string for each number. */

#define JSON_NUMBERS(id, start)                                                \
    "{\"version\":0,\"name\":\"-\",\"origin\":{\"name\":\"-\",\"id\":" id      \
    ",\"version\":2,\"connection\":{\"type\":\"IN\",\"address type\":"         \
    "\"IP4\",\"address\":\"127.0.0.1\"}},\"time\":[{\"start\":" start          \
    ",\"stop\":0}]}"

    struct {
        const char *json;
        bool valid;
        uint64_t id;
        uint64_t start;
    } data[] = {
        {JSON_NUMBERS("1", "0"), true, 1, 0},
        {JSON_NUMBERS("\"1\"", "\"0\""), true, 1, 0},
        {JSON_NUMBERS("\"9007199254740993\"", "\"9007199254740993\""), true,
         9007199254740993ULL, 9007199254740993ULL},
        {JSON_NUMBERS("9007199254740993", "9007199254740993"), true,
         9007199254740993ULL, 9007199254740993ULL},
        {JSON_NUMBERS("\"18446744073709551615\"", "0"), true, UINT64_MAX, 0},
        {JSON_NUMBERS("\"18446744073709551616\"", "0"), false, 0, 0},
        {JSON_NUMBERS("1", "\"18446744073709551616\""), false, 0, 0},
        {JSON_NUMBERS("\"\"", "0"), false, 0, 0},
        {JSON_NUMBERS("\"-1\"", "0"), false, 0, 0},
        {JSON_NUMBERS("\"+1\"", "0"), false, 0, 0},
        {JSON_NUMBERS("\" 1\"", "0"), false, 0, 0},
        {JSON_NUMBERS("\"1 \"", "0"), false, 0, 0},
        {JSON_NUMBERS("\"1a\"", "0"), false, 0, 0},
        {JSON_NUMBERS("\"1.0\"", "0"), false, 0, 0},
        {JSON_NUMBERS("\"0x10\"", "0"), false, 0, 0},
        {JSON_NUMBERS("true", "0"), false, 0, 0},
        {JSON_NUMBERS("null", "0"), false, 0, 0},
        {JSON_NUMBERS("[1]", "0"), false, 0, 0},
    };

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        ov_value *json = ov_value_json_parse(
            data[i].json, strlen(data[i].json), ov_value_config_default(),
            NULL);
        testrun(json);

        ov_sdp_session *session = ov_sdp_from_value(json);

        if (data[i].valid != (NULL != session)) {
            fprintf(stderr, "%s: %s\n", session ? "session of" : "no session",
                    data[i].json);
            testrun(false);
        }

        if (session) {
            testrun(data[i].id == session->origin.id);
            testrun(session->time);
            testrun(data[i].start == session->time->start);
        }

        testrun(NULL == ov_sdp_session_free(session));
        testrun(NULL == ov_value_free(json));
    }

#undef JSON_NUMBERS

    // a bandwidth is a string in no case: it is below INTPTR_MAX
    const char *bandwidth = CHECK_JSON_HEAD ",\"bandwidth\":{\"AS\":\"64\"}"
        CHECK_JSON_TIME "}";
    ov_value *json = ov_value_json_parse(
        bandwidth, strlen(bandwidth), ov_value_config_default(), NULL);
    testrun(json);
    testrun(NULL == ov_sdp_from_value(json));
    testrun(NULL == ov_value_free(json));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_value_flag_and_value_attribute(void) {

    /* "a=x" and "a=x:1" in one section were parsed, but there was no
     * value of the session at all. The flag is a null within the array of
     * the key. */

    struct {
        const char *attributes;
        const char *json;
    } data[] = {
        {"a=x\r\na=x:1\r\n", "[null,\"1\"]"},
        {"a=x:1\r\na=x\r\n", "[\"1\",null]"},
        {"a=x:1\r\na=x:2\r\na=x\r\n", "[\"1\",\"2\",null]"},
        {"a=x\r\na=x:1\r\na=x:2\r\n", "[null,\"1\",\"2\"]"},
        {"a=x:1\r\na=x\r\na=x:2\r\n", "[\"1\",null,\"2\"]"},
    };

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        // for the session and for a media description
        for (int media = 0; media < 2; media++) {

            char in[400] = {0};
            int len = snprintf(in, sizeof(in), CHECK_SDP_HEAD "%s%s",
                               media ? "m=audio 1 RTP/AVP 0\r\n" : "",
                               data[i].attributes);
            testrun((len > 0) && ((size_t)len < sizeof(in)));

            ov_sdp_session *session = ov_sdp_parse(in, (size_t)len);
            testrun(session);

            ov_value *out = ov_sdp_to_value(session);
            testrun(out);

            const ov_value *x = ov_value_pointer_get(
                out, media ? "/description/0/attributes/x" : "/attributes/x");
            testrun(x);

            char *text = ov_value_json_encode(x);
            testrun(text);
            testrun(0 == strcmp(text, data[i].json));
            text = ov_data_pointer_free(text);

            // and back, in the order of the lines
            ov_sdp_session *again = ov_sdp_from_value(out);
            testrun(again);

            char *string = ov_sdp_stringify(again, false);
            testrun(string);
            testrun(0 == strcmp(string, in));
            string = ov_data_pointer_free(string);

            testrun(NULL == ov_sdp_session_free(again));
            testrun(NULL == ov_value_free(out));
            testrun(NULL == ov_sdp_session_free(session));
        }
    }

    // the flag given twice is one flag, also next to values
    const char *twice = CHECK_SDP_HEAD "a=x\r\na=x:1\r\na=x\r\n";
    ov_sdp_session *session = ov_sdp_parse(twice, strlen(twice));
    testrun(session);
    ov_value *out = ov_sdp_to_value(session);
    testrun(out);
    char *text = ov_value_json_encode(ov_value_pointer_get(out, "/attributes/x"));
    testrun(text);
    testrun(0 == strcmp(text, "[null,\"1\"]"));
    text = ov_data_pointer_free(text);
    testrun(NULL == ov_value_free(out));
    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_from_value_wipes_strings(void) {

    const char *in = "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
                     "a=ice-pwd:secretsecretsecretsecret00\r\n";

    ov_sdp_session *session = ov_sdp_parse(in, strlen(in));
    testrun(session);

    ov_value *value = ov_sdp_to_value(session);
    testrun(value);

    wiped_frees = 0;
    wiped_nonzero = 0;

    // the SDP written to validate the session made of the value
    ov_sdp_session *back = ov_sdp_from_value(value);
    testrun(back);
    testrun(1 == wiped_frees);
    testrun(0 == wiped_nonzero);
    back = ov_sdp_session_free(back);
    value = ov_value_free(value);

    // the SDP of ov_sdp_session_to_value
    value = ov_sdp_session_to_value(session);
    testrun(value);
    testrun(2 == wiped_frees);
    testrun(0 == wiped_nonzero);
    value = ov_value_free(value);

    // the SDP with the escaped line ends replaced
    value = ov_value_string("v=0\\r\\no=- 1 1 IN IP4 127.0.0.1\\r\\ns=-"
                            "\\r\\nt=0 0\\r\\na=ice-pwd:secret\\r\\n");
    testrun(value);
    back = ov_sdp_session_from_value(value);
    testrun(back);
    testrun(3 == wiped_frees);
    testrun(0 == wiped_nonzero);

    back = ov_sdp_session_free(back);
    value = ov_value_free(value);
    ov_sdp_session_free(session);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sdp_to_value);
    testrun_test(test_ov_sdp_json_zone_without_repeat);
    testrun_test(test_ov_sdp_session_from_value);
    testrun_test(test_ov_sdp_session_to_value);
    testrun_test(check_to_value_repeated_attributes);
    testrun_test(check_from_value_invalid_lists);
    testrun_test(check_from_value_numbers);

    testrun_test(check_from_value_full);
    testrun_test(check_from_value_rejected);
    testrun_test(check_value_helper_functions);
    testrun_test(check_session_string_values);
    testrun_test(check_value_numbers_exact);
    testrun_test(check_value_flag_and_value_attribute);
    testrun_test(check_from_value_wipes_strings);

    return testrun_counter;
}

testrun_run(all_tests);
