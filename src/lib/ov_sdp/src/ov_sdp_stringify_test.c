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
        @file           ov_sdp_stringify_test.c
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
#include "ov_sdp_stringify.c"
#include <ov_test/testrun.h>
#include "../include/ov_sdp_attribute.h"

int test_ov_sdp_stringify(void) {

    ov_sdp_session *session = NULL;
    ov_sdp_list *node = NULL;
    ov_sdp_connection *connection = NULL;
    ov_sdp_description *description = NULL;
    ov_sdp_time *time = NULL;

    char *output = NULL;
    char *expect = NULL;

    session = ov_sdp_session_create();
    session->time = calloc(1, sizeof(ov_sdp_time));

    testrun(!ov_sdp_stringify(NULL, false));
    testrun(!ov_sdp_stringify(session, false));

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

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->info = "info";
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->uri = "http://openvocs.org";
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->email = calloc(1, sizeof(ov_sdp_list));
    session->email->value = "someone@mail";
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "someoneelse@mail";
    testrun(ov_node_push((void **)&session->email, node));
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->phone = calloc(1, sizeof(ov_sdp_list));
    session->phone->value = "+1234";
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "+5678(name)";
    testrun(ov_node_push((void **)&session->phone, node));
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->connection = calloc(1, sizeof(ov_sdp_connection));
    session->connection->nettype = "IN";
    session->connection->addrtype = "IP4";
    session->connection->address = "0.0.0.0";

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->bandwidth = ov_dict_create(ov_dict_string_key_config(255));
    testrun(ov_dict_set(session->bandwidth, strdup("1"), (void *)1, NULL));
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    testrun(ov_dict_set(session->bandwidth, strdup("2"), (void *)2, NULL));
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    node = calloc(1, sizeof(ov_sdp_list));
    node->key = "1";
    node->value = "1s 1d 1m";
    testrun(ov_node_push((void **)&session->time->repeat, node));

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    node = calloc(1, sizeof(ov_sdp_list));
    node->key = "2";
    node->value = "2s 2d 2m";
    testrun(ov_node_push((void **)&session->time->repeat, node));

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    node = calloc(1, sizeof(ov_sdp_list));
    node->key = "2882844526";
    node->value = "-25s";
    testrun(ov_node_push((void **)&session->time->zone, node));

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->key = "clear:text";
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    testrun(ov_sdp_attribute_add(&session->attributes, "1", NULL));
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    testrun(ov_sdp_attribute_add(&session->attributes, "2", "two"));
    testrun(ov_sdp_attribute_add(&session->attributes, "2", "x"));
    testrun(ov_sdp_attribute_add(&session->attributes, "3", "y"));
    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n"
             "a=2:two\r\n"
             "a=2:x\r\n"
             "a=3:y\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->description = calloc(1, sizeof(ov_sdp_description));
    session->description->media.name = "audio";
    session->description->media.protocol = "RTP/AVP";
    session->description->media.port = 12345;
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "100";
    testrun(ov_node_push((void **)&session->description->media.formats, node));

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n"
             "a=2:two\r\n"
             "a=2:x\r\n"
             "a=3:y\r\n"
             "m=audio 12345 RTP/AVP 100\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    session->description->media.port2 = 6789;

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n"
             "a=2:two\r\n"
             "a=2:x\r\n"
             "a=3:y\r\n"
             "m=audio 12345/6789 RTP/AVP 100\r\n";

    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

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

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n"
             "a=2:two\r\n"
             "a=2:x\r\n"
             "a=3:y\r\n"
             "m=audio 12345/6789 RTP/AVP 100\r\n"
             "i=info\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "b=3:3\r\n"
             "k=prompt\r\n"
             "a=1:one\r\n"
             "a=2:x\r\n"
             "a=2:y\r\n";
    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    description = calloc(1, sizeof(ov_sdp_description));
    testrun(ov_node_push((void **)&session->description, description));

    description->media.name = "video";
    description->media.protocol = "RTP/AVP";
    description->media.port = 1;
    node = calloc(1, sizeof(ov_sdp_list));
    node->value = "101";
    testrun(ov_node_push((void **)&description->media.formats, node));

    // z= belongs to the last t= block (RFC 8866 5), move it along
    time = calloc(1, sizeof(ov_sdp_time));
    time->start = 1234567890;
    time->stop = 1234567890;
    time->zone = session->time->zone;
    session->time->zone = NULL;
    testrun(ov_node_push((void **)&session->time, time));

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "t=1234567890 1234567890\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n"
             "a=2:two\r\n"
             "a=2:x\r\n"
             "a=3:y\r\n"
             "m=audio 12345/6789 RTP/AVP 100\r\n"
             "i=info\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "b=3:3\r\n"
             "k=prompt\r\n"
             "a=1:one\r\n"
             "a=2:x\r\n"
             "a=2:y\r\n"
             "m=video 1 RTP/AVP 101\r\n";
    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    connection = calloc(1, sizeof(ov_sdp_connection));
    testrun(connection);
    testrun(
        ov_node_push((void **)&session->description->connection, connection));
    connection->nettype = "1";
    connection->addrtype = "2";
    connection->address = "3";

    connection = calloc(1, sizeof(ov_sdp_connection));
    testrun(connection);
    testrun(
        ov_node_push((void **)&session->description->connection, connection));
    connection->nettype = "4";
    connection->addrtype = "5";
    connection->address = "6";

    expect = "v=0\r\n"
             "o=- 0 0 net type addr\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=http://openvocs.org\r\n"
             "e=someone@mail\r\n"
             "e=someoneelse@mail\r\n"
             "p=+1234\r\n"
             "p=+5678(name)\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "t=0 0\r\n"
             "r=1 1s 1d 1m\r\n"
             "r=2 2s 2d 2m\r\n"
             "t=1234567890 1234567890\r\n"
             "z=2882844526 -25s\r\n"
             "k=clear:text\r\n"
             "a=1\r\n"
             "a=2:two\r\n"
             "a=2:x\r\n"
             "a=3:y\r\n"
             "m=audio 12345/6789 RTP/AVP 100\r\n"
             "i=info\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "c=1 2 3\r\n"
             "c=4 5 6\r\n"
             "b=1:1\r\n"
             "b=2:2\r\n"
             "b=3:3\r\n"
             "k=prompt\r\n"
             "a=1:one\r\n"
             "a=2:x\r\n"
             "a=2:y\r\n"
             "m=video 1 RTP/AVP 101\r\n";
    output = ov_sdp_stringify(session, false);
    testrun(output);
    // testrun_log("\n------\n%s<- output | expect ->\n%s------\n", output,
    // expect);
    testrun(0 == strncmp(output, expect, strlen(expect)));
    output = ov_data_pointer_free(output);

    testrun(NULL == ov_sdp_session_free(session));
    return testrun_log_success();
}

int check_stringify_media_connections(void) {

    /* Each c= line of a media description was compared with the size of
     * the whole buffer instead of what is left of it, the second one could
     * be written behind the end of the buffer (1024 bytes at first). */

    for (size_t first = 400; first <= 1100; first += 50) {

        char one[1200] = {0};
        char two[700] = {0};
        char attr[200] = {0};

        memset(one, 'a', first);
        memset(two, 'b', 600);
        memset(attr, 'c', 160);

        char in[4096] = {0};
        int len = snprintf(in, sizeof(in),
                           "v=0\r\n"
                           "o=- 1 2 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 1 RTP/AVP 0\r\n"
                           "c=IN IP4 %s\r\n"
                           "c=IN IP4 %s\r\n"
                           "a=%s\r\n",
                           one, two, attr);

        testrun((0 < len) && ((size_t)len < sizeof(in)));

        // exact size, without terminator
        char *exact = malloc(len);
        testrun(exact);
        memcpy(exact, in, len);

        testrun(ov_sdp_validate(exact, len));

        ov_sdp_session *session = ov_sdp_parse(exact, len);
        testrun(session);

        char *out = ov_sdp_stringify(session, false);
        testrun(out);
        testrun((size_t)len == strlen(out));
        testrun(0 == memcmp(out, in, len));

        ov_sdp_session *copy = ov_sdp_parse(out, strlen(out));
        testrun(copy);

        free(out);
        free(exact);
        testrun(NULL == ov_sdp_session_free(session));
        testrun(NULL == ov_sdp_session_free(copy));
    }

    return testrun_log_success();
}

int check_written_lines(void) {

    const char *plain = "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n";

    /* ------------------------------------------------------------------
     * A value with a line break is no value of a line: it was written
     * as it is, and so as further lines.
     * ------------------------------------------------------------------ */

    ov_sdp_session *session = ov_sdp_parse(plain, strlen(plain));
    testrun(session);

    char *string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, plain));
    string = ov_data_pointer_free(string);

    const char *name = session->name;

    session->name = "x\r\nt=0 0\r\nm=audio 9 RTP/AVP 0\r\nc=IN IP4 6.6.6.6";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->name = "x\ny";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->name = name;

    session->info = "i\r\na=evil";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->info = "some info";
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(strstr(string, "i=some info\r\n"));
    string = ov_data_pointer_free(string);
    session->info = NULL;

    session->uri = "u\r\na=evil";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->uri = "http://x y";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->uri = "http://openvocs.org/sdp";
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(strstr(string, "u=http://openvocs.org/sdp\r\n"));
    string = ov_data_pointer_free(string);
    session->uri = NULL;

    session->key = "clear:k\r\na=evil";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->key = "promp";
    testrun(NULL == ov_sdp_stringify(session, false));
    session->key = "prompt";
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(strstr(string, "k=prompt\r\n"));
    string = ov_data_pointer_free(string);
    session->key = NULL;

    session = ov_sdp_session_free(session);

    // ... the same with a JSON string, which is unescaped when read
    const char *json_string =
        "{\"version\":0,\"name\":\"x\\r\\na=evil\","
        "\"origin\":{\"name\":\"-\",\"id\":1,\"version\":2,"
        "\"connection\":{\"nettype\":\"IN\",\"addrtype\":\"IP4\","
        "\"address\":\"1.2.3.4\"}},"
        "\"time\":[{\"start\":0,\"stop\":0}]}";

    ov_value *json =
        ov_value_json_parse(json_string, strlen(json_string), ov_value_config_default(), NULL);
    testrun(json);

    session = ov_sdp_from_value(json);

    if (session) {
        testrun(NULL == ov_sdp_stringify(session, false));
        session = ov_sdp_session_free(session);
    }

    json = ov_value_free(json);

    testrun(!ov_sdp_is_text("a\rb", 3));
    testrun(!ov_sdp_is_text("a\nb", 3));
    testrun(!ov_sdp_is_text("a\0b", 3));
    testrun(ov_sdp_is_text("a b", 3));
    testrun(!ov_sdp_is_key("promp", 5));
    testrun(!ov_sdp_is_key("prompt\r\n", 8));
    testrun(ov_sdp_is_key("prompt", 6));

    /* ------------------------------------------------------------------
     * A large session: the buffer to write to grew 100 times by 1024
     * bytes, a session above that was parsed, but not written or copied.
     * ------------------------------------------------------------------ */

    const size_t value_size = 300 * 1000;
    const char *intro = "a=x:";

    size_t size = strlen(plain) + strlen(intro) + value_size + 2;
    char *large = malloc(size + 1);
    testrun(large);

    memcpy(large, plain, strlen(plain));
    memcpy(large + strlen(plain), intro, strlen(intro));
    memset(large + strlen(plain) + strlen(intro), 'v', value_size);
    memcpy(large + size - 2, "\r\n", 3);

    session = ov_sdp_parse(large, size);
    testrun(session);

    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(size == strlen(string));
    testrun(0 == strcmp(string, large));
    string = ov_data_pointer_free(string);

    ov_sdp_session *copy = ov_sdp_session_copy(session);
    testrun(copy);
    copy = ov_sdp_session_free(copy);

    session = ov_sdp_session_free(session);
    free(large);

    return testrun_log_success();
}

int check_parser_and_serializer_regressions(void) {

    // 1. validate_origin must reject empty username (matching ov_sdp_parse)
    const char *empty_user = "v=0\r\n"
                             "o= 1 2 IN IP4 127.0.0.1\r\n"
                             "s=x\r\n"
                             "t=0 0\r\n";
    testrun(!ov_sdp_validate(empty_user, strlen(empty_user)));
    testrun(NULL == ov_sdp_parse(empty_user, strlen(empty_user)));

    // 2. validate_time_write: reject 9-digit 999999999 and CRLF injection in r= key
    const char *base_sdp = "v=0\r\n"
                           "o=- 1 1 IN IP4 127.0.0.1\r\n"
                           "s=x\r\n"
                           "t=0 0\r\n";
    ov_sdp_session *s = ov_sdp_parse(base_sdp, strlen(base_sdp));
    testrun(s);

    s->time->start = 999999999;
    testrun(NULL == ov_sdp_stringify(s, false));
    s->time->start = 1000000000;
    char *ok = ov_sdp_stringify(s, false);
    testrun(ok);
    free(ok);

    ov_sdp_list rep = {.key = "1d\r\na=injected", .value = "1h 0"};
    s->time->repeat = &rep;
    testrun(NULL == ov_sdp_stringify(s, false));

    // Missing offset in r= value
    rep.key = "1d";
    rep.value = "1h";
    testrun(NULL == ov_sdp_stringify(s, false));

    // Multi-token z= value
    s->time->repeat = NULL;
    ov_sdp_list zn = {.key = "2882844526", .value = "-1h 2h"};
    s->time->zone = &zn;
    testrun(NULL == ov_sdp_stringify(s, false));
    s->time->zone = NULL;
    s = ov_sdp_session_free(s);

    // 3. ov_sdp_session_from_value works with standard JSON CRLF strings
    ov_value *jstr = ov_value_string(base_sdp);
    testrun(jstr);
    s = ov_sdp_session_from_value(jstr);
    testrun(s);
    s = ov_sdp_session_free(s);
    jstr = ov_value_free(jstr);

    // 4. ov_sdp_from_value rejects non-string optional info/uri/key
    s = ov_sdp_parse(base_sdp, strlen(base_sdp));
    ov_value *jobj = ov_sdp_to_value(s);
    testrun(jobj);
    s = ov_sdp_session_free(s);

    testrun(ov_value_object_set(jobj, OV_KEY_INFO, ov_value_number(123)));
    testrun(NULL == ov_sdp_from_value(jobj));
    ov_value_object_del(jobj, OV_KEY_INFO);

    testrun(ov_value_object_set(jobj, OV_KEY_URI, ov_value_true()));
    testrun(NULL == ov_sdp_from_value(jobj));
    ov_value_object_del(jobj, OV_KEY_URI);

    testrun(ov_value_object_set(jobj, OV_KEY_KEY, ov_value_null()));
    testrun(NULL == ov_sdp_from_value(jobj));
    jobj = ov_value_free(jobj);

    // 5. Large SDP with 2000 attributes parses in linear time
    size_t n_attr = 2000;
    size_t cap = strlen(base_sdp) + n_attr * 16 + 1;
    char *big = calloc(1, cap);
    testrun(big);
    size_t pos = (size_t)snprintf(big, cap, "%s", base_sdp);
    for (size_t i = 0; i < n_attr; i++)
        pos += (size_t)snprintf(big + pos, cap - pos, "a=k%zu:v\r\n", i);

    s = ov_sdp_parse(big, pos);
    testrun(s);
    size_t cnt = 0;
    for (ov_sdp_list *n = s->attributes; n; n = ov_node_next(n))
        cnt++;
    testrun(cnt == n_attr);
    s = ov_sdp_session_free(s);
    free(big);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

/* Sets a field of the session to some invalid content, expects stringify to
 * reject the session and resets the field again. */
#define CHECK_STRINGIFY_REJECTED(lvalue, bad)                                  \
    do {                                                                       \
        __typeof__(lvalue) saved__ = (lvalue);                                 \
        (lvalue) = (bad);                                                      \
        char *out__ = ov_sdp_stringify(session, false);                        \
        (lvalue) = saved__;                                                    \
        testrun(NULL == out__);                                                \
    } while (0)

/* Calls a writer with each buffer size from 0 up to the length of the
 * expected string, which MUST fail without writing behind the size given,
 * and with the first size which fits, which MUST write the expected string.
 * CALL uses the variables buf, size and next. */
#define CHECK_WRITE_SIZES(CALL, EXPECT)                                        \
    do {                                                                       \
        const size_t need__ = strlen(EXPECT);                                  \
        testrun(need__ + 2 < sizeof(buf));                                     \
        for (size = 0; size <= need__; size++) {                               \
            memset(buf, 0, sizeof(buf));                                       \
            no_space = false;                                                  \
            testrun(!(CALL));                                                  \
            testrun(no_space);                                                 \
            testrun(0 == buf[size]);                                           \
        }                                                                      \
        size = need__ + 1;                                                     \
        memset(buf, 0, sizeof(buf));                                           \
        next = NULL;                                                           \
        no_space = false;                                                      \
        testrun(CALL);                                                         \
        testrun(!no_space);                                                    \
        testrun(0 == strcmp(buf, EXPECT));                                     \
        testrun(next == buf + need__);                                         \
    } while (0)

/*----------------------------------------------------------------------------*/

int check_stringify_rejects_invalid_session(void) {

    const char *plain = "v=0\r\n"
                        "o=- 1 2 IN IP4 1.2.3.4\r\n"
                        "s=x\r\n"
                        "t=0 0\r\n";

    ov_sdp_session *session = ov_sdp_parse(plain, strlen(plain));
    testrun(session);

    char *string = NULL;

    /* v= o= s= */

    CHECK_STRINGIFY_REJECTED(session->name, NULL);
    CHECK_STRINGIFY_REJECTED(session->origin.name, NULL);
    CHECK_STRINGIFY_REJECTED(session->origin.name, "user name");
    CHECK_STRINGIFY_REJECTED(session->origin.connection.nettype, NULL);
    CHECK_STRINGIFY_REJECTED(session->origin.connection.nettype, "I N");
    CHECK_STRINGIFY_REJECTED(session->origin.connection.addrtype, NULL);
    CHECK_STRINGIFY_REJECTED(session->origin.connection.addrtype, "IP 4");
    CHECK_STRINGIFY_REJECTED(session->origin.connection.address, NULL);
    CHECK_STRINGIFY_REJECTED(session->origin.connection.address, "1.2.3.4 x");
    CHECK_STRINGIFY_REJECTED(session->origin.connection.address, "");

    /* t= r= z= */

    CHECK_STRINGIFY_REJECTED(session->time, NULL);
    CHECK_STRINGIFY_REJECTED(session->time->stop, 999999999);
    CHECK_STRINGIFY_REJECTED(session->time->stop, 1);

    ov_sdp_list repeat = {.key = "7d", .value = "1h 0 25h"};
    ov_sdp_list repeat2 = {.key = "604800", .value = "3600 0"};
    repeat.node.next = &repeat2.node;
    session->time->repeat = &repeat;

    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, "v=0\r\n"
                                "o=- 1 2 IN IP4 1.2.3.4\r\n"
                                "s=x\r\n"
                                "t=0 0\r\n"
                                "r=7d 1h 0 25h\r\n"
                                "r=604800 3600 0\r\n"));
    string = ov_data_pointer_free(string);

    CHECK_STRINGIFY_REJECTED(repeat.key, NULL);
    CHECK_STRINGIFY_REJECTED(repeat.key, "7x");
    CHECK_STRINGIFY_REJECTED(repeat.value, NULL);
    CHECK_STRINGIFY_REJECTED(repeat.value, "1h");
    CHECK_STRINGIFY_REJECTED(repeat.value, "1x 0 25h");
    CHECK_STRINGIFY_REJECTED(repeat.value, "1h 0x 25h");
    CHECK_STRINGIFY_REJECTED(repeat.value, "1h 0 25x");
    CHECK_STRINGIFY_REJECTED(repeat.value, "1h 0 ");
    CHECK_STRINGIFY_REJECTED(repeat.value, "1h 0 -25h");
    CHECK_STRINGIFY_REJECTED(repeat2.key, NULL);
    CHECK_STRINGIFY_REJECTED(repeat2.value, "3600");

    session->time->repeat = NULL;

    ov_sdp_list zone = {.key = "2882844526", .value = "-1h"};
    ov_sdp_list zone2 = {.key = "2898848070", .value = "0"};
    zone.node.next = &zone2.node;
    session->time->zone = &zone;

    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, "v=0\r\n"
                                "o=- 1 2 IN IP4 1.2.3.4\r\n"
                                "s=x\r\n"
                                "t=0 0\r\n"
                                "z=2882844526 -1h 2898848070 0\r\n"));
    string = ov_data_pointer_free(string);

    CHECK_STRINGIFY_REJECTED(zone.key, NULL);
    CHECK_STRINGIFY_REJECTED(zone.key, "288284452");
    CHECK_STRINGIFY_REJECTED(zone.key, "288284452x");
    CHECK_STRINGIFY_REJECTED(zone.value, NULL);
    CHECK_STRINGIFY_REJECTED(zone.value, "-1x");
    CHECK_STRINGIFY_REJECTED(zone2.key, NULL);
    CHECK_STRINGIFY_REJECTED(zone2.value, NULL);
    CHECK_STRINGIFY_REJECTED(zone2.value, "");

    /* z= is allowed after the last t= block only */

    ov_sdp_time last = {.start = 3000000000, .stop = 3000003600};
    session->time->node.next = &last.node;

    testrun(NULL == ov_sdp_stringify(session, false));

    session->time->zone = NULL;
    last.zone = &zone;

    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, "v=0\\r\\n"
                                "o=- 1 2 IN IP4 1.2.3.4\\r\\n"
                                "s=x\\r\\n"
                                "t=0 0\\r\\n"
                                "t=3000000000 3000003600\\r\\n"
                                "z=2882844526 -1h 2898848070 0\\r\\n"));
    string = ov_data_pointer_free(string);

    CHECK_STRINGIFY_REJECTED(last.start, 999999999);
    CHECK_STRINGIFY_REJECTED(last.stop, 999999999);

    session->time->node.next = NULL;

    /* e= p= */

    ov_sdp_list email = {.value = "j.doe@example.com (Jane Doe)"};
    ov_sdp_list email2 = {.value = "x@example.com"};
    email.node.next = &email2.node;
    session->email = &email;

    ov_sdp_list phone = {.value = "+1 617 555-6011"};
    ov_sdp_list phone2 = {.value = "+49 30 1234"};
    phone.node.next = &phone2.node;
    session->phone = &phone;

    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, "v=0\\r\\n"
                                "o=- 1 2 IN IP4 1.2.3.4\\r\\n"
                                "s=x\\r\\n"
                                "e=j.doe@example.com (Jane Doe)\\r\\n"
                                "e=x@example.com\\r\\n"
                                "p=+1 617 555-6011\\r\\n"
                                "p=+49 30 1234\\r\\n"
                                "t=0 0\\r\\n"));
    string = ov_data_pointer_free(string);

    CHECK_STRINGIFY_REJECTED(email.value, NULL);
    CHECK_STRINGIFY_REJECTED(email.value, "x@example.com\r\na=evil");
    CHECK_STRINGIFY_REJECTED(email2.value, NULL);
    CHECK_STRINGIFY_REJECTED(email2.value, "x@example.com\ne=y@example.com");
    CHECK_STRINGIFY_REJECTED(phone.value, NULL);
    CHECK_STRINGIFY_REJECTED(phone.value, "+1 617\r\na=evil");
    CHECK_STRINGIFY_REJECTED(phone2.value, NULL);
    CHECK_STRINGIFY_REJECTED(phone2.value, "phone");

    session->email = NULL;
    session->phone = NULL;

    /* c= */

    ov_sdp_connection connection = {
        .nettype = "IN", .addrtype = "IP6", .address = "::1"};
    ov_sdp_connection connection2 = {
        .nettype = "IN", .addrtype = "IP4", .address = "5.6.7.8"};

    session->connection = &connection;

    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, "v=0\\r\\n"
                                "o=- 1 2 IN IP4 1.2.3.4\\r\\n"
                                "s=x\\r\\n"
                                "c=IN IP6 ::1\\r\\n"
                                "t=0 0\\r\\n"));
    string = ov_data_pointer_free(string);

    CHECK_STRINGIFY_REJECTED(connection.nettype, NULL);
    CHECK_STRINGIFY_REJECTED(connection.nettype, "I/N");
    CHECK_STRINGIFY_REJECTED(connection.addrtype, NULL);
    CHECK_STRINGIFY_REJECTED(connection.addrtype, "IP6\r\n");
    CHECK_STRINGIFY_REJECTED(connection.address, NULL);
    CHECK_STRINGIFY_REJECTED(connection.address, "::1\r\nc=IN IP4 6.6.6.6");

    // more than one connection of the session
    CHECK_STRINGIFY_REJECTED(connection.node.next, &connection2.node);

    session->connection = NULL;

    /* b= */

    session->bandwidth = ov_sdp_bandwidth_create();
    testrun(session->bandwidth);

    // empty dict, no line
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, plain));
    string = ov_data_pointer_free(string);

    testrun(ov_dict_set(session->bandwidth, strdup("A S"), (void *)1, NULL));
    testrun(NULL == ov_sdp_stringify(session, false));
    testrun(ov_dict_del(session->bandwidth, "A S"));

    testrun(ov_dict_set(session->bandwidth, strdup("AS\r\na=evil"), (void *)1,
                        NULL));
    testrun(NULL == ov_sdp_stringify(session, false));
    testrun(ov_dict_del(session->bandwidth, "AS\r\na=evil"));

    /* More entries than fit the entries on the stack, written in the
     * order of the keys independent of the order they are set. */

    char expect[1024] = {0};
    size_t used = (size_t)snprintf(expect, sizeof(expect),
                                   "v=0\\r\\n"
                                   "o=- 1 2 IN IP4 1.2.3.4\\r\\n"
                                   "s=x\\r\\n");

    for (intptr_t i = 20; i > 0; i--) {

        char key[10] = {0};
        snprintf(key, sizeof(key), "X-%02i", (int)i);
        testrun(
            ov_dict_set(session->bandwidth, strdup(key), (void *)(i * 10), NULL));
    }

    for (int i = 1; i <= 20; i++) {

        used += (size_t)snprintf(expect + used, sizeof(expect) - used,
                                 "b=X-%02i:%i\\r\\n", i, i * 10);
        testrun(used < sizeof(expect));
    }

    used += (size_t)snprintf(expect + used, sizeof(expect) - used, "t=0 0\\r\\n");
    testrun(used < sizeof(expect));

    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, expect));
    string = ov_data_pointer_free(string);

    session->bandwidth = ov_sdp_bandwidth_free(session->bandwidth);

    /* a= */

    ov_sdp_list attribute = {.key = "recvonly"};
    ov_sdp_list attribute2 = {.key = "tool", .value = "openvocs 1.0"};
    ov_sdp_list attribute3 = {.key = "empty", .value = ""};
    attribute.node.next = &attribute2.node;
    attribute2.node.next = &attribute3.node;
    session->attributes = &attribute;
    session->key = "base64:AAAA";

    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, "v=0\\r\\n"
                                "o=- 1 2 IN IP4 1.2.3.4\\r\\n"
                                "s=x\\r\\n"
                                "t=0 0\\r\\n"
                                "k=base64:AAAA\\r\\n"
                                "a=recvonly\\r\\n"
                                "a=tool:openvocs 1.0\\r\\n"
                                "a=empty\\r\\n"));
    string = ov_data_pointer_free(string);

    CHECK_STRINGIFY_REJECTED(attribute.key, NULL);
    CHECK_STRINGIFY_REJECTED(attribute.key, "recv only");
    CHECK_STRINGIFY_REJECTED(attribute2.key, NULL);
    CHECK_STRINGIFY_REJECTED(attribute2.key, "tool:x");
    CHECK_STRINGIFY_REJECTED(attribute2.value, "openvocs\r\na=evil");
    CHECK_STRINGIFY_REJECTED(attribute3.value, "\n");

    session->attributes = NULL;
    session->key = NULL;

    // unchanged after all of the resets
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, plain));
    string = ov_data_pointer_free(string);

    testrun(NULL == ov_sdp_session_free(session));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stringify_rejects_invalid_description(void) {

    const char *plain = "v=0\r\n"
                        "o=- 1 2 IN IP4 1.2.3.4\r\n"
                        "s=x\r\n"
                        "t=0 0\r\n";

    ov_sdp_session *session = ov_sdp_parse(plain, strlen(plain));
    testrun(session);

    char *string = NULL;

    ov_sdp_list format = {.value = "0"};
    ov_sdp_list format2 = {.value = "101"};
    format.node.next = &format2.node;

    ov_sdp_list format3 = {.value = "99"};

    ov_sdp_connection connection = {
        .nettype = "IN", .addrtype = "IP4", .address = "224.2.1.1/127/2"};

    ov_sdp_list attribute = {.key = "rtpmap", .value = "0 PCMU/8000"};
    ov_sdp_list attribute2 = {.key = "sendonly"};
    attribute.node.next = &attribute2.node;

    ov_sdp_description first = {.media.name = "audio",
                                .media.protocol = "RTP/AVP",
                                .media.port = 49170,
                                .media.port2 = 2,
                                .media.formats = &format,
                                .info = "some title",
                                .key = "uri:https://openvocs.org/key",
                                .connection = &connection,
                                .attributes = &attribute};

    ov_sdp_description second = {.media.name = "video",
                                 .media.protocol = "udp",
                                 .media.port = 0,
                                 .media.formats = &format3};

    first.node.next = &second.node;

    first.bandwidth = ov_sdp_bandwidth_create();
    testrun(first.bandwidth);
    testrun(ov_dict_set(first.bandwidth, strdup("CT"), (void *)128, NULL));
    testrun(ov_dict_set(first.bandwidth, strdup("AS"), (void *)64, NULL));

    session->description = &first;

    const char *expect = "v=0\\r\\n"
                         "o=- 1 2 IN IP4 1.2.3.4\\r\\n"
                         "s=x\\r\\n"
                         "t=0 0\\r\\n"
                         "m=audio 49170/2 RTP/AVP 0 101\\r\\n"
                         "i=some title\\r\\n"
                         "c=IN IP4 224.2.1.1/127/2\\r\\n"
                         "b=AS:64\\r\\n"
                         "b=CT:128\\r\\n"
                         "k=uri:https://openvocs.org/key\\r\\n"
                         "a=rtpmap:0 PCMU/8000\\r\\n"
                         "a=sendonly\\r\\n"
                         "m=video 0 udp 99\\r\\n";

    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, expect));
    string = ov_data_pointer_free(string);

    /* m= */

    CHECK_STRINGIFY_REJECTED(first.media.name, NULL);
    CHECK_STRINGIFY_REJECTED(first.media.name, "au dio");
    CHECK_STRINGIFY_REJECTED(first.media.protocol, NULL);
    CHECK_STRINGIFY_REJECTED(first.media.protocol, "RTP AVP");
    CHECK_STRINGIFY_REJECTED(first.media.protocol, "RTP/AVP\r\na=evil");
    CHECK_STRINGIFY_REJECTED(first.media.formats, NULL);
    CHECK_STRINGIFY_REJECTED(format.value, NULL);
    CHECK_STRINGIFY_REJECTED(format2.value, NULL);
    CHECK_STRINGIFY_REJECTED(format2.value, "10 1");
    CHECK_STRINGIFY_REJECTED(format2.value, "101\r\nc=IN IP4 6.6.6.6");

    // ... the second one is checked as the first one
    CHECK_STRINGIFY_REJECTED(second.media.name, NULL);
    CHECK_STRINGIFY_REJECTED(second.media.protocol, "u d p");
    CHECK_STRINGIFY_REJECTED(second.media.formats, NULL);
    CHECK_STRINGIFY_REJECTED(format3.value, "");

    /* i= c= b= k= a= of a description */

    CHECK_STRINGIFY_REJECTED(first.info, "some\r\ntitle");
    CHECK_STRINGIFY_REJECTED(second.info, "some\ntitle");

    CHECK_STRINGIFY_REJECTED(connection.nettype, NULL);
    CHECK_STRINGIFY_REJECTED(connection.addrtype, "IP 4");
    CHECK_STRINGIFY_REJECTED(connection.address, "224.2.1.1 127");

    CHECK_STRINGIFY_REJECTED(first.key, "uri");
    CHECK_STRINGIFY_REJECTED(first.key, "prompt\r\na=evil");
    CHECK_STRINGIFY_REJECTED(second.key, "unknown:x");

    CHECK_STRINGIFY_REJECTED(attribute.key, NULL);
    CHECK_STRINGIFY_REJECTED(attribute.value, "0 PCMU/8000\r\na=evil");
    CHECK_STRINGIFY_REJECTED(attribute2.key, "send only");

    testrun(ov_dict_set(first.bandwidth, strdup("A:S"), (void *)1, NULL));
    testrun(NULL == ov_sdp_stringify(session, false));
    testrun(ov_dict_del(first.bandwidth, "A:S"));

    // unchanged after all of the resets
    string = ov_sdp_stringify(session, true);
    testrun(string);
    testrun(0 == strcmp(string, expect));
    string = ov_data_pointer_free(string);

    first.bandwidth = ov_sdp_bandwidth_free(first.bandwidth);
    session->description = NULL;

    testrun(NULL == ov_sdp_session_free(session));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stringify_buffer_limits(void) {

    /* Each of the writers is used with a buffer too small for the content,
     * which is how the buffer of ov_sdp_stringify is found to be too small. */

    char buf[1024] = {0};
    char *next = NULL;
    size_t size = 0;
    bool no_space = false;

    ov_sdp_session session = {.version = 0,
                              .name = "name",
                              .origin.name = "jdoe",
                              .origin.id = 2890844526,
                              .origin.version = 2890842807,
                              .origin.connection.nettype = "IN",
                              .origin.connection.addrtype = "IP4",
                              .origin.connection.address = "10.47.16.5"};

    /* v= o= s= */

    testrun(validate_vos(&session));
    testrun(!validate_vos(NULL));

    /* The version of SDP is 0 (RFC 8866 5.1): any other was written
     * as "v=<n>", which ov_sdp_parse and ov_sdp_validate refuse. */

    for (int v = 1; v <= UINT8_MAX; v++) {
        session.version = (uint8_t)v;
        testrun(!validate_vos(&session));
    }
    session.version = 0;
    testrun(validate_vos(&session));

    CHECK_WRITE_SIZES(write_vos(&session, buf, size, false, &next, &no_space),
                      "v=0\r\n"
                      "o=jdoe 2890844526 2890842807 IN IP4 10.47.16.5\r\n"
                      "s=name\r\n");

    CHECK_WRITE_SIZES(write_vos(&session, buf, size, true, &next, &no_space),
                      "v=0\\r\\n"
                      "o=jdoe 2890844526 2890842807 IN IP4 10.47.16.5\\r\\n"
                      "s=name\\r\\n");

    /* some line */

    CHECK_WRITE_SIZES(write_line(buf, size, false, &next, 'i', "some info", &no_space),
                      "i=some info\r\n");
    CHECK_WRITE_SIZES(write_line(buf, size, true, &next, 'k', "prompt", &no_space),
                      "k=prompt\\r\\n");

    // empty content is a line, but the minimum size is 5
    memset(buf, 0, sizeof(buf));
    no_space = false;
    testrun(!write_line(buf, 4, false, &next, 'u', "", &no_space));
    testrun(no_space);
    testrun(0 == buf[0]);
    testrun(write_line(buf, 5, false, &next, 'u', "", &no_space));
    testrun(0 == strcmp(buf, "u=\r\n"));
    testrun(next == buf + 4);

    /* what fails with any size is no lack of space */

    no_space = false;
    testrun(!write_line(NULL, 100, false, &next, 'i', "info", &no_space));
    testrun(!write_line(buf, 100, false, NULL, 'i', "info", &no_space));
    testrun(!write_line(buf, 100, false, &next, 'i', NULL, &no_space));
    testrun(!no_space);

    /* lines of a list */

    ov_sdp_list item = {.value = "a@b.c"};
    ov_sdp_list item2 = {.value = "d@e.f"};
    item.node.next = &item2.node;

    CHECK_WRITE_SIZES(write_node_lines(buf, size, false, &next, 'e', &item, &no_space),
                      "e=a@b.c\r\n"
                      "e=d@e.f\r\n");
    CHECK_WRITE_SIZES(write_node_lines(buf, size, true, &next, 'e', &item, &no_space),
                      "e=a@b.c\\r\\n"
                      "e=d@e.f\\r\\n");

    item2.value = NULL;
    no_space = false;
    testrun(!write_node_lines(buf, sizeof(buf), false, &next, 'e', &item, &no_space));
    testrun(!no_space);
    item2.value = "d@e.f";

    testrun(validate_pointer_list(&item, "email", ov_sdp_is_email));
    testrun(!validate_pointer_list(NULL, "email", ov_sdp_is_email));
    testrun(!validate_pointer_list(&item, "phone", ov_sdp_is_phone));

    /* c= */

    ov_sdp_connection connection = {
        .nettype = "IN", .addrtype = "IP4", .address = "1.2.3.4"};
    ov_sdp_connection connection2 = {
        .nettype = "IN", .addrtype = "IP6", .address = "FF15::101/3"};
    connection.node.next = &connection2.node;

    testrun(validate_connection_pointers(&connection));

    CHECK_WRITE_SIZES(write_connections(&connection, buf, size, false, &next, &no_space),
                      "c=IN IP4 1.2.3.4\r\n"
                      "c=IN IP6 FF15::101/3\r\n");
    CHECK_WRITE_SIZES(write_connections(&connection, buf, size, true, &next, &no_space),
                      "c=IN IP4 1.2.3.4\\r\\n"
                      "c=IN IP6 FF15::101/3\\r\\n");

    /* b= */

    ov_dict *bandwidth = ov_sdp_bandwidth_create();
    testrun(bandwidth);

    testrun(!validate_bandwith(NULL));
    testrun(validate_bandwith(bandwidth));

    // nothing to write is fine with any size
    next = NULL;
    testrun(write_bandwith(bandwidth, buf, 0, false, &next, &no_space));
    testrun(next == buf);

    testrun(ov_dict_set(bandwidth, strdup("TIAS"), (void *)64000, NULL));
    testrun(ov_dict_set(bandwidth, strdup("AS"), (void *)64, NULL));
    testrun(ov_dict_set(bandwidth, strdup("CT"), (void *)0, NULL));

    testrun(validate_bandwith(bandwidth));

    CHECK_WRITE_SIZES(write_bandwith(bandwidth, buf, size, false, &next, &no_space),
                      "b=AS:64\r\n"
                      "b=CT:0\r\n"
                      "b=TIAS:64000\r\n");
    CHECK_WRITE_SIZES(write_bandwith(bandwidth, buf, size, true, &next, &no_space),
                      "b=AS:64\\r\\n"
                      "b=CT:0\\r\\n"
                      "b=TIAS:64000\\r\\n");

    // callbacks of the dict
    testrun(validate_bandwith_entry(NULL, NULL, NULL));
    testrun(validate_bandwith_entry("AS", NULL, NULL));
    testrun(!validate_bandwith_entry("A S", NULL, NULL));

    struct container_bandwidth_write container = {
        .lineend = "\r\n", .size = sizeof(buf), .ptr = buf};

    memset(buf, 0, sizeof(buf));
    testrun(write_bandwith_entry(NULL, (void *)1, &container));
    testrun(container.ptr == buf);
    testrun(0 == buf[0]);
    testrun(!write_bandwith_entry("AS", (void *)1, NULL));
    testrun(write_bandwith_entry("AS", (void *)1, &container));
    testrun(container.ptr == buf + 8);
    testrun(container.size == sizeof(buf) - 8);
    testrun(0 == strcmp(buf, "b=AS:1\r\n"));

    struct container_bandwidth_entry entries[2] = {0};
    struct container_bandwidth_collect collect = {
        .entries = entries, .count = 0, .capacity = 2};

    testrun(collect_bandwith_entry(NULL, (void *)1, &collect));
    testrun(0 == collect.count);
    testrun(!collect_bandwith_entry("AS", (void *)1, NULL));
    testrun(collect_bandwith_entry("CT", (void *)1, &collect));
    testrun(collect_bandwith_entry("AS", (void *)2, &collect));
    testrun(2 == collect.count);
    testrun(0 == strcmp(entries[0].key, "CT"));
    testrun((void *)1 == entries[0].value);
    testrun(0 == strcmp(entries[1].key, "AS"));
    testrun((void *)2 == entries[1].value);
    // full
    testrun(!collect_bandwith_entry("X", (void *)3, &collect));
    testrun(2 == collect.count);

    testrun(0 < compare_bandwidth_entries(&entries[0], &entries[1]));
    testrun(0 > compare_bandwidth_entries(&entries[1], &entries[0]));
    testrun(0 == compare_bandwidth_entries(&entries[1], &entries[1]));

    /* t= r= z= */

    ov_sdp_list repeat = {.key = "7d", .value = "1h 0 25h"};
    ov_sdp_list repeat2 = {.key = "1d", .value = "30m 0"};
    repeat.node.next = &repeat2.node;

    ov_sdp_list zone = {.key = "2882844526", .value = "-1h"};
    ov_sdp_list zone2 = {.key = "2898848070", .value = "0"};
    zone.node.next = &zone2.node;

    ov_sdp_time time = {.start = 0, .stop = 0, .repeat = &repeat};
    ov_sdp_time time2 = {
        .start = 2873397496, .stop = 2873404696, .zone = &zone};
    time.node.next = &time2.node;

    session.time = &time;

    testrun(validate_time_write(&session));
    testrun(!validate_time_write(NULL));

    CHECK_WRITE_SIZES(write_time(&session, buf, size, false, &next, &no_space),
                      "t=0 0\r\n"
                      "r=7d 1h 0 25h\r\n"
                      "r=1d 30m 0\r\n"
                      "t=2873397496 2873404696\r\n"
                      "z=2882844526 -1h 2898848070 0\r\n");
    CHECK_WRITE_SIZES(write_time(&session, buf, size, true, &next, &no_space),
                      "t=0 0\\r\\n"
                      "r=7d 1h 0 25h\\r\\n"
                      "r=1d 30m 0\\r\\n"
                      "t=2873397496 2873404696\\r\\n"
                      "z=2882844526 -1h 2898848070 0\\r\\n");

    CHECK_WRITE_SIZES(write_time_entries(&repeat, buf, size, 'r', "\r\n", &next, &no_space),
                      "r=7d 1h 0 25h\r\n"
                      "r=1d 30m 0\r\n");
    CHECK_WRITE_SIZES(write_time_entries(&zone, buf, size, 'z', "\r\n", &next, &no_space),
                      "z=2882844526 -1h 2898848070 0\r\n");

    no_space = false;
    testrun(!write_time_entries(NULL, buf, sizeof(buf), 'r', "\r\n", &next, &no_space));
    testrun(!write_time_entries(&repeat, NULL, sizeof(buf), 'r', "\r\n", &next, &no_space));
    testrun(!write_time_entries(&repeat, buf, sizeof(buf), 'r', NULL, &next, &no_space));
    testrun(!write_time_entries(&repeat, buf, sizeof(buf), 'r', "\r\n", NULL, &no_space));
    testrun(!no_space);

    /* a repeat without value fails with a buffer large enough */

    repeat2.value = NULL;
    no_space = false;
    testrun(!write_time(&session, buf, sizeof(buf), false, &next, &no_space));
    testrun(!no_space);
    repeat2.value = "30m 0";

    /* a= */

    ov_sdp_list attribute = {.key = "rtpmap", .value = "0 PCMU/8000"};
    ov_sdp_list attribute2 = {.key = "sendonly"};
    ov_sdp_list attribute3 = {.key = "x", .value = ""};
    attribute.node.next = &attribute2.node;
    attribute2.node.next = &attribute3.node;

    testrun(validate_attributes_write(&attribute));
    testrun(!validate_attributes_write(NULL));

    CHECK_WRITE_SIZES(write_attributes(&attribute, buf, size, false, &next, &no_space),
                      "a=rtpmap:0 PCMU/8000\r\n"
                      "a=sendonly\r\n"
                      "a=x\r\n");
    CHECK_WRITE_SIZES(write_attributes(&attribute, buf, size, true, &next, &no_space),
                      "a=rtpmap:0 PCMU/8000\\r\\n"
                      "a=sendonly\\r\\n"
                      "a=x\\r\\n");

    testrun(!write_attributes(NULL, buf, sizeof(buf), false, &next, &no_space));
    testrun(!write_attributes(&attribute, NULL, sizeof(buf), false, &next, &no_space));
    testrun(!write_attributes(&attribute, buf, sizeof(buf), false, NULL, &no_space));

    /* m= */

    ov_sdp_list format = {.value = "0"};
    ov_sdp_list format2 = {.value = "101"};
    format.node.next = &format2.node;

    ov_sdp_list format3 = {.value = "99"};

    ov_sdp_description first = {.media.name = "audio",
                                .media.protocol = "RTP/AVP",
                                .media.port = 49170,
                                .media.port2 = 2,
                                .media.formats = &format,
                                .info = "title",
                                .key = "prompt",
                                .connection = &connection,
                                .bandwidth = bandwidth,
                                .attributes = &attribute};

    ov_sdp_description second = {.media.name = "video",
                                 .media.protocol = "udp",
                                 .media.port = 9,
                                 .media.formats = &format3};

    first.node.next = &second.node;

    testrun(validate_description_write(&first));
    testrun(!validate_description_write(NULL));

    CHECK_WRITE_SIZES(write_description(&first, buf, size, false, &next, &no_space),
                      "m=audio 49170/2 RTP/AVP 0 101\r\n"
                      "i=title\r\n"
                      "c=IN IP4 1.2.3.4\r\n"
                      "c=IN IP6 FF15::101/3\r\n"
                      "b=AS:64\r\n"
                      "b=CT:0\r\n"
                      "b=TIAS:64000\r\n"
                      "k=prompt\r\n"
                      "a=rtpmap:0 PCMU/8000\r\n"
                      "a=sendonly\r\n"
                      "a=x\r\n"
                      "m=video 9 udp 99\r\n");

    CHECK_WRITE_SIZES(write_description(&first, buf, size, true, &next, &no_space),
                      "m=audio 49170/2 RTP/AVP 0 101\\r\\n"
                      "i=title\\r\\n"
                      "c=IN IP4 1.2.3.4\\r\\n"
                      "c=IN IP6 FF15::101/3\\r\\n"
                      "b=AS:64\\r\\n"
                      "b=CT:0\\r\\n"
                      "b=TIAS:64000\\r\\n"
                      "k=prompt\\r\\n"
                      "a=rtpmap:0 PCMU/8000\\r\\n"
                      "a=sendonly\\r\\n"
                      "a=x\\r\\n"
                      "m=video 9 udp 99\\r\\n");

    no_space = false;
    testrun(!write_description(NULL, buf, sizeof(buf), false, &next, &no_space));
    testrun(!write_description(&first, NULL, sizeof(buf), false, &next, &no_space));
    testrun(!write_description(&first, buf, sizeof(buf), false, NULL, &no_space));
    testrun(!no_space);


    bandwidth = ov_sdp_bandwidth_free(bandwidth);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_stringify_wipes_buffer(void) {

    /* The buffer which was too small held a part of the session: it is set
     * to 0 before it is freed, as the one of a write which failed. */

    char in[4096] = {0};
    char pwd[2000] = {0};
    memset(pwd, 'p', sizeof(pwd) - 1);

    snprintf(in, sizeof(in),
             "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n"
             "a=ice-pwd:%s\r\n",
             pwd);

    ov_sdp_session *session = ov_sdp_parse(in, strlen(in));
    testrun(session);

    wiped_frees = 0;
    wiped_nonzero = 0;

    char *out = ov_sdp_stringify(session, false);
    testrun(out);
    testrun(0 == strcmp(in, out));

    // 1024 -> 2048 -> 4096: two buffers were too small
    testrun(2 == wiped_frees);
    testrun(0 == wiped_nonzero);

    free(out);

    // a write which fails (invalid version) frees its buffer wiped
    session->version = 1;
    testrun(NULL == ov_sdp_stringify(session, false));
    testrun(3 == wiped_frees);
    testrun(0 == wiped_nonzero);

    ov_sdp_session_free(session);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stringify_grows_buffer(void) {

    /* The buffer starts with 1024 bytes and is doubled, whenever one of the
     * items does not fit. Each of the items is made the one which crosses
     * the end of the buffer once. */

    char filler[1500] = {0};
    char in[4096] = {0};
    char second[1100] = {0};

    memset(second, 'x', sizeof(second) - 1);

    const char *formats[] = {
        /* i= of the session */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\ni=%s\r\nt=0 0\r\n",
        /* u= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nu=%s\r\nt=0 0\r\n",
        /* e= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\ne=%s@x.org\r\nt=0 0\r\n",
        /* c= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nc=IN IP4 %s\r\nt=0 0\r\n",
        /* b= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nb=%s:1\r\nt=0 0\r\n",
        /* s= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=%s\r\nt=0 0\r\n",
        /* k= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\nk=clear:%s\r\n",
        /* a= of the session */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\na=%s\r\n",
        /* m= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\nm=%s 1 udp 0\r\n",
        /* format of m= */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\nm=audio 1 udp %s\r\n",
        /* i= of the description */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n"
        "m=audio 1 udp 0\r\ni=%s\r\n",
        /* b= of the description */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n"
        "m=audio 1 udp 0\r\nb=%s:7\r\n",
        /* k= of the description */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n"
        "m=audio 1 udp 0\r\nk=clear:%s\r\n",
        /* a= of the description */
        "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n"
        "m=audio 1 udp 0\r\na=key:%s\r\n",
    };

    for (size_t f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {

        /* around the end of the first buffer, and above the size of it */

        for (size_t fill = 940; fill <= 1400; fill += (fill < 1030) ? 1 : 185) {

            memset(filler, 0, sizeof(filler));
            memset(filler, 'f', fill);

            // content of the format with the filler in place of %s
            const char *mark = strstr(formats[f], "%s");
            testrun(mark);

            int len = snprintf(in, sizeof(in), "%.*s%s%s",
                               (int)(mark - formats[f]), formats[f], filler,
                               mark + 2);
            testrun((0 < len) && ((size_t)len < sizeof(in)));

            ov_sdp_session *session = ov_sdp_parse(in, (size_t)len);
            testrun(session);

            char *out = ov_sdp_stringify(session, false);
            testrun(out);
            testrun((size_t)len == strlen(out));
            testrun(0 == strcmp(out, in));
            out = ov_data_pointer_free(out);

            testrun(NULL == ov_sdp_session_free(session));
        }
    }

    /* t= r= z= and p= at the end of the first buffer */

    for (size_t fill = 900; fill <= 1030; fill++) {

        memset(filler, 0, sizeof(filler));
        memset(filler, 'f', fill);

        int len = snprintf(in, sizeof(in),
                           "v=0\r\n"
                           "o=- 1 2 IN IP4 1.2.3.4\r\n"
                           "s=%s\r\n"
                           "p=+1 617 555-6011\r\n"
                           "t=0 0\r\n"
                           "r=7d 1h 0 25h\r\n"
                           "t=2873397496 2873404696\r\n"
                           "z=2882844526 -1h 2898848070 0\r\n",
                           filler);

        testrun((0 < len) && ((size_t)len < sizeof(in)));

        ov_sdp_session *session = ov_sdp_parse(in, (size_t)len);
        testrun(session);

        char *out = ov_sdp_stringify(session, false);
        testrun(out);
        testrun((size_t)len == strlen(out));
        testrun(0 == strcmp(out, in));
        out = ov_data_pointer_free(out);

        testrun(NULL == ov_sdp_session_free(session));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sdp_stringify);
    testrun_test(check_stringify_media_connections);
    testrun_test(check_written_lines);
    testrun_test(check_parser_and_serializer_regressions);
    testrun_test(check_stringify_rejects_invalid_session);
    testrun_test(check_stringify_rejects_invalid_description);
    testrun_test(check_stringify_buffer_limits);
    testrun_test(check_stringify_grows_buffer);
    testrun_test(check_stringify_wipes_buffer);

    return testrun_counter;
}

testrun_run(all_tests);
