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
        @file           ov_sdp_parse_test.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        ------------------------------------------------------------------------
*/
#include "ov_sdp_parse.c"
static bool create_masked_attributes(ov_sdp_list **head, char *start,
                                     size_t length, char **next) {
    return create_masked_attributes_bounded(head, start, length, next, NULL);
}
static bool create_masked_descriptions(ov_sdp_description **head, char *line,
                                       size_t length, char **next) {
    return create_masked_descriptions_bounded(head, line, length, next, NULL);
}
#include <ov_test/testrun.h>
#include "../include/ov_sdp_attribute.h"

int test_ov_sdp_parse(void) {

    ov_sdp_session *session = NULL;

    char *string = "v=0\r\n"
                   "o=u 1 2 n a x\r\n"
                   "s=n\r\n"
                   "t=0 0\r\n";

    size_t len = strlen(string);

    testrun(!ov_sdp_parse(NULL, 0));
    testrun(!ov_sdp_parse(string, 0));
    testrun(!ov_sdp_parse(NULL, len));

    session = ov_sdp_parse(string, len);
    testrun(session);

    /*
     *      Check session structure
     */

    testrun(0 == session->version);
    testrun(NULL != session->name);

    testrun(NULL != session->origin.name);
    testrun(1 == session->origin.id);
    testrun(2 == session->origin.version);
    testrun(NULL != session->origin.connection.nettype);
    testrun(NULL != session->origin.connection.addrtype);
    testrun(NULL != session->origin.connection.address);

    testrun(NULL != session->time);
    testrun(0 == session->time->start);
    testrun(0 == session->time->stop);

    testrun(NULL == session->info);
    testrun(NULL == session->uri);
    testrun(NULL == session->key);

    testrun(NULL == session->connection);
    testrun(NULL == session->email);
    testrun(NULL == session->phone);

    testrun(NULL == session->bandwidth);
    testrun(NULL == session->attributes);
    testrun(NULL == session->description);

    /*
     *      value check
     */

    testrun(0 == strncmp(session->name, "n", 1));
    testrun(0 == strncmp(session->origin.name, "u", 1));
    testrun(0 == strncmp(session->origin.connection.nettype, "n", 1));
    testrun(0 == strncmp(session->origin.connection.addrtype, "a", 1));
    testrun(0 == strncmp(session->origin.connection.address, "x", 1));

    // ov_buffer_dump(stdout, sess->buffer);

    session = ov_sdp_session_free(session);

    /* The version of SDP is 0, there is no other (RFC 8866 5.1):
     * ov_sdp_validate refuses whatever else, so does the parser */

    string = "v=1\r\n"
             "o=user 1234 5678 net type addr\r\n"
             "s=name\r\n"
             "t=0 1234567890\r\n";

    testrun(!ov_sdp_validate(string, strlen(string)));
    testrun(!ov_sdp_parse(string, strlen(string)));

    string = "v=0\r\n"
             "o=user 1234 5678 net type addr\r\n"
             "s=name\r\n"
             "t=0 1234567890\r\n";

    len = strlen(string);

    testrun(ov_sdp_validate(string, len));
    session = ov_sdp_parse(string, len);
    testrun(session);

    /*
     *      Check session structure
     */

    testrun(0 == session->version);
    testrun(NULL != session->name);

    testrun(NULL != session->origin.name);
    testrun(1234 == session->origin.id);
    testrun(5678 == session->origin.version);
    testrun(NULL != session->origin.connection.nettype);
    testrun(NULL != session->origin.connection.addrtype);
    testrun(NULL != session->origin.connection.address);

    testrun(NULL != session->time);
    testrun(0 == session->time->start);
    testrun(1234567890 == session->time->stop);

    testrun(NULL == session->info);
    testrun(NULL == session->uri);
    testrun(NULL == session->key);

    testrun(NULL == session->connection);
    testrun(NULL == session->email);
    testrun(NULL == session->phone);

    testrun(NULL == session->bandwidth);
    testrun(NULL == session->attributes);
    testrun(NULL == session->description);

    /*
     *      value check
     */

    testrun(0 == strncmp(session->name, "name", 4));
    testrun(0 == strncmp(session->origin.name, "user", 4));
    testrun(0 == strncmp(session->origin.connection.nettype, "net", 3));
    testrun(0 == strncmp(session->origin.connection.addrtype, "type", 4));
    testrun(0 == strncmp(session->origin.connection.address, "addr", 4));

    // ov_buffer_dump(stdout, sess->buffer);

    session = ov_sdp_session_free(session);

    /*
     *      Check wrong input to min items
     */

    string = "v 1\r\n"
             "o=user 1234 5678 net type addr\r\n"
             "s=name\r\n"
             "t=0 1234567890\r\n";

    len = strlen(string);
    testrun(!ov_sdp_parse(string, len));

    string = "v=0\r\n"
             "s=name\r\n"
             "o=user 1234 5678 net type addr\r\n"
             "t=0 1234567890\r\n";

    len = strlen(string);
    testrun(!ov_sdp_parse(string, len));

    string = "v=0\r\n"
             "o=user 5678 net type addr\r\n"
             "s=name\r\n"
             "t=0 1234567890\r\n";

    len = strlen(string);
    testrun(!ov_sdp_parse(string, len));

    string = "v=0\r\n"
             "o=user 1234 5678 net type addr\r\n"
             "s=name\r\n"
             "t=0 3\r\n";

    len = strlen(string);
    testrun(!ov_sdp_parse(string, len));

    string = "v=0\r\n"
             "o=user 1234 5678 net type addr\r\n"
             "t=0 1234567890\r\n";

    len = strlen(string);
    testrun(!ov_sdp_parse(string, len));

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "i=info\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->info);
    testrun(0 == strncmp(session->info, "info", 4));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "u=http://info.de\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(0 == strncmp(session->uri, "http://info.de", 14));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "e=e@mail\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(0 == strncmp(session->email->value, "e@mail", 6));
    session = ov_sdp_session_free(session);

    ov_sdp_list *node = NULL;
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "e=e@mail\r\n"
             "e=a@mail\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(0 == strncmp(session->email->value, "e@mail", 6));
    node = ov_node_next(session->email);
    testrun(node);
    testrun(0 == strncmp(node->value, "a@mail", 6));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "p=+123\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session);
    testrun(0 == strncmp(session->phone->value, "+123", 4));
    session = ov_sdp_session_free(session);

    node = NULL;
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "p=+123\r\n"
             "p=+456(safe)\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(0 == strncmp(session->phone->value, "+123", 4));
    node = ov_node_next(session->phone);
    testrun(0 == strncmp(node->value, "+456(safe)", 10));
    session = ov_sdp_session_free(session);

    node = NULL;
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "c=net type addr\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->connection);
    testrun(0 == strncmp(session->connection->nettype, "net", 3));
    testrun(0 == strncmp(session->connection->addrtype, "type", 4));
    testrun(0 == strncmp(session->connection->address, "addr", 4));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "c=net type addr\r\n"
             "c=1 2 3\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    testrun(!ov_sdp_parse(string, len));

    node = NULL;
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "b=one:1\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session);
    testrun(session->bandwidth);
    testrun(1 == (intptr_t)ov_dict_get(session->bandwidth, "one"));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "b=one:1\r\n"
             "b=two:2\r\n"
             "b=three:3\r\n"
             "t=0 0\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->bandwidth);
    testrun(1 == (intptr_t)ov_dict_get(session->bandwidth, "one"));
    testrun(2 == (intptr_t)ov_dict_get(session->bandwidth, "two"));
    testrun(3 == (intptr_t)ov_dict_get(session->bandwidth, "three"));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "k=prompt\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->key);
    testrun(0 == strncmp(session->key, "prompt", 6));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "a=prompt\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->attributes);
    testrun(0 == strncmp(session->attributes->key, "prompt", 6));
    testrun(0 == session->attributes->value);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "a=prompt\r\n"
             "a=x:y\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->attributes);
    testrun(0 == strncmp(session->attributes->key, "prompt", 6));
    node = ov_node_next(session->attributes);
    testrun(0 == strncmp(node->key, "x", 1));
    testrun(0 == strncmp(node->value, "y", 1));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "a=prompt\r\n"
             "a=x:y\r\n"
             "a=x:z\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->attributes);
    testrun(0 == strncmp(session->attributes->key, "prompt", 6));
    node = ov_node_next(session->attributes);
    testrun(0 == strncmp(node->key, "x", 1));
    testrun(0 == strncmp(node->value, "y", 1));
    node = ov_node_next(node);
    testrun(0 == strncmp(node->key, "x", 1));
    testrun(0 == strncmp(node->value, "z", 1));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    session = ov_sdp_session_free(session);

    ov_sdp_description *desc = NULL;
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=audio 2/3 RTP/AVP 4 5 6 7\r\n"
             "m=1 2 3 4\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "audio", 5));
    testrun(0 == strncmp(session->description->media.protocol, "RTP/AVP", 7));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(4 == ov_node_count(session->description->media.formats));
    node = ov_node_next(session->description->media.formats);
    testrun(0 == strncmp(node->value, "5", 1));
    node = ov_node_next(node);
    testrun(0 == strncmp(node->value, "6", 1));
    node = ov_node_next(node);
    testrun(0 == strncmp(node->value, "7", 1));
    testrun(2 == session->description->media.port);
    testrun(3 == session->description->media.port2);
    testrun(2 == ov_node_count(session->description));
    desc = ov_node_next(session->description);
    testrun(0 == strncmp(desc->media.name, "1", 1));
    testrun(0 == strncmp(desc->media.protocol, "3", 1));
    testrun(0 == strncmp(desc->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(desc->media.formats));
    testrun(2 == desc->media.port);
    testrun(0 == desc->media.port2);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "i=info\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(0 == strncmp(session->description->info, "info", 4));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "i=info\r\n"
             "m=5 6 7 8\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(0 == strncmp(session->description->info, "info", 4));
    desc = ov_node_next(session->description);
    testrun(0 == strncmp(desc->media.name, "5", 1));
    testrun(0 == strncmp(desc->media.protocol, "7", 1));
    testrun(0 == strncmp(desc->media.formats->value, "8", 1));
    testrun(1 == ov_node_count(desc->media.formats));
    testrun(6 == desc->media.port);
    testrun(0 == desc->media.port2);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "c=net type addr\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(0 == strncmp(session->description->connection->nettype, "net", 3));
    testrun(0 ==
            strncmp(session->description->connection->addrtype, "type", 4));
    testrun(0 == strncmp(session->description->connection->address, "addr", 4));
    session = ov_sdp_session_free(session);

    ov_sdp_connection *connection = NULL;
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "c=net type addr\r\n"
             "c=1 2 3\r\n"
             "c=4 5 6\r\n"
             "m=5 6 7 8\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(0 == strncmp(session->description->connection->nettype, "net", 3));
    testrun(0 ==
            strncmp(session->description->connection->addrtype, "type", 4));
    testrun(0 == strncmp(session->description->connection->address, "addr", 4));
    testrun(3 == ov_node_count(session->description->connection));
    connection = ov_node_next(session->description->connection);
    testrun(0 == strncmp(connection->nettype, "1", 1));
    testrun(0 == strncmp(connection->addrtype, "2", 1));
    testrun(0 == strncmp(connection->address, "3", 1));
    connection = ov_node_next(connection);
    testrun(0 == strncmp(connection->nettype, "4", 1));
    testrun(0 == strncmp(connection->addrtype, "5", 1));
    testrun(0 == strncmp(connection->address, "6", 1));
    desc = ov_node_next(session->description);
    testrun(0 == strncmp(desc->media.name, "5", 1));
    testrun(0 == strncmp(desc->media.protocol, "7", 1));
    testrun(0 == strncmp(desc->media.formats->value, "8", 1));
    testrun(1 == ov_node_count(desc->media.formats));
    testrun(6 == desc->media.port);
    testrun(0 == desc->media.port2);
    session = ov_sdp_session_free(session);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "b=one:1\r\n"
             "b=two:2\r\n"
             "b=three:3\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->bandwidth);
    testrun(1 == (intptr_t)ov_dict_get(session->description->bandwidth, "one"));
    testrun(2 == (intptr_t)ov_dict_get(session->description->bandwidth, "two"));
    testrun(3 ==
            (intptr_t)ov_dict_get(session->description->bandwidth, "three"));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "b=one:1\r\n"
             "b=two:2\r\n"
             "b=three:3\r\n"
             "m=5 6 7 8\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->bandwidth);
    testrun(1 == (intptr_t)ov_dict_get(session->description->bandwidth, "one"));
    testrun(2 == (intptr_t)ov_dict_get(session->description->bandwidth, "two"));
    testrun(3 ==
            (intptr_t)ov_dict_get(session->description->bandwidth, "three"));
    desc = ov_node_next(session->description);
    testrun(0 == strncmp(desc->media.name, "5", 1));
    testrun(0 == strncmp(desc->media.protocol, "7", 1));
    testrun(0 == strncmp(desc->media.formats->value, "8", 1));
    testrun(1 == ov_node_count(desc->media.formats));
    testrun(6 == desc->media.port);
    testrun(0 == desc->media.port2);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "k=prompt\r\n"
             "m=5 6 7 8\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->key);
    testrun(0 == strncmp(session->description->key, "prompt", 6));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "k=prompt\r\n"
             "m=5 6 7 8\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->key);
    testrun(0 == strncmp(session->description->key, "prompt", 6));
    desc = ov_node_next(session->description);
    testrun(0 == strncmp(desc->media.name, "5", 1));
    testrun(0 == strncmp(desc->media.protocol, "7", 1));
    testrun(0 == strncmp(desc->media.formats->value, "8", 1));
    testrun(1 == ov_node_count(desc->media.formats));
    testrun(6 == desc->media.port);
    testrun(0 == desc->media.port2);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "a=x:y\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->attributes);
    testrun(0 == strncmp(session->description->attributes->key, "x", 1));
    testrun(0 == strncmp(session->description->attributes->value, "y", 1));
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "a=x:y\r\n"
             "a=z\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->attributes);
    testrun(0 == strncmp(session->description->attributes->key, "x", 1));
    testrun(0 == strncmp(session->description->attributes->value, "y", 1));
    node = ov_node_next(session->description->attributes);
    testrun(0 == strncmp(node->key, "z", 1));
    testrun(0 == node->value);
    session = ov_sdp_session_free(session);

    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "m=1 2 3 4\r\n"
             "a=x:y\r\n"
             "a=x\r\n"
             "m=5 6 7 8\r\n";
    ;

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(session->description);
    testrun(0 == strncmp(session->description->media.name, "1", 1));
    testrun(0 == strncmp(session->description->media.protocol, "3", 1));
    testrun(0 == strncmp(session->description->media.formats->value, "4", 1));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(2 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    testrun(session->description->attributes);
    testrun(0 == strncmp(session->description->attributes->key, "x", 1));
    testrun(0 == strncmp(session->description->attributes->value, "y", 1));
    node = ov_node_next(session->description->attributes);
    testrun(0 == strncmp(node->key, "x", 1));
    testrun(0 == node->value);
    desc = ov_node_next(session->description);
    testrun(0 == strncmp(desc->media.name, "5", 1));
    testrun(0 == strncmp(desc->media.protocol, "7", 1));
    testrun(0 == strncmp(desc->media.formats->value, "8", 1));
    testrun(1 == ov_node_count(desc->media.formats));
    testrun(6 == desc->media.port);
    testrun(0 == desc->media.port2);
    session = ov_sdp_session_free(session);

    /*
     *      Firefox example
     */
    string = "v=0\r\n"
             "o=mozilla...THIS_IS_SDPARTA-70.0.1 1391370773220577571 0 IN "
             "IP4 0.0.0.0\r\n"
             "s=-\r\n"
             "t=0 0\r\n"
             "a=fingerprint:sha-256 "
             "0B:E9:A9:4F:8B:38:A2:35:AA:B9:41:0F:64:C7:FE:A6:A7:4F:75:E4:"
             "F2:CC:A4:5B:C9:07:F1:13:36:CC:05:2D\r\n"
             "a=ice-options:trickle\r\n"
             "a=msid-semantic:WMS *\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVP 100\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "a=sendrecv\r\n"
             "a=fmtp:100 maxplaybackrate=48000;stereo=1;useinbandfec=1\r\n"
             "a=ice-pwd:eb6f342865269bb691cce2c73f27d836\r\n"
             "a=ice-ufrag:eb8dd7cb\r\n"
             "a=mid:0\r\n"
             "a=msid:{267c6307-3c24-4762-85e8-c8e8e8346fcf} "
             "{1cc30fae-3974-4671-a210-5788043d2259}\r\n"
             "a=rtcp-mux\r\n"
             "a=rtpmap:100 opus/48000/2\r\n"
             "a=setup:active\r\n"
             "a=ssrc:3835337359 "
             "cname:{d5014593-8812-4140-9535-1ca252a3dc10}\r\n";

    len = strlen(string);
    session = ov_sdp_parse(string, len);
    testrun(0 == session->version);
    testrun(NULL != session->name);

    testrun(NULL != session->origin.name);
    testrun(1391370773220577571 == session->origin.id);
    testrun(0 == session->origin.version);
    testrun(NULL != session->origin.connection.nettype);
    testrun(NULL != session->origin.connection.addrtype);
    testrun(NULL != session->origin.connection.address);

    testrun(NULL != session->time);
    testrun(0 == session->time->start);
    testrun(0 == session->time->stop);

    testrun(NULL == session->info);
    testrun(NULL == session->uri);
    testrun(NULL == session->key);

    testrun(NULL == session->connection);
    testrun(NULL == session->email);
    testrun(NULL == session->phone);

    testrun(NULL == session->bandwidth);
    testrun(NULL != session->attributes);
    testrun(NULL != session->description);

    /*
     *      value check
     */
    char *str = "-";
    testrun(0 == strncmp(session->name, str, strlen(str)));
    str = "mozilla...THIS_IS_SDPARTA-70.0.1";
    testrun(0 == strncmp(session->origin.name, str, strlen(str)));
    str = "IN";
    testrun(0 == strncmp(session->origin.connection.nettype, str, strlen(str)));
    str = "IP4";
    testrun(0 ==
            strncmp(session->origin.connection.addrtype, str, strlen(str)));
    str = "0.0.0.0";
    testrun(0 == strncmp(session->origin.connection.address, str, strlen(str)));

    testrun(3 == ov_node_count(session->attributes));
    str = "sha-256 "
          "0B:E9:A9:4F:8B:38:A2:35:AA:B9:41:0F:64:C7:FE:A6:A7:4F:75:E4:F2:"
          "CC:A4:5B:C9:07:F1:13:36:CC:05:2D";
    testrun(0 ==
            strncmp(ov_sdp_attribute_get(session->attributes, "fingerprint"),
                    str, strlen(str)));

    str = "trickle";
    testrun(0 ==
            strncmp(ov_sdp_attribute_get(session->attributes, "ice-options"),
                    str, strlen(str)));

    str = "WMS *";
    testrun(0 ==
            strncmp(ov_sdp_attribute_get(session->attributes, "msid-semantic"),
                    str, strlen(str)));

    testrun(1 == ov_node_count(session->description));
    testrun(10 == ov_node_count(session->description->attributes));

    str = "audio";
    testrun(0 == strncmp(session->description->media.name, str, strlen(str)));
    str = "UDP/TLS/RTP/SAVP";
    testrun(0 ==
            strncmp(session->description->media.protocol, str, strlen(str)));
    str = "100";
    testrun(0 == strncmp(session->description->media.formats->value, str,
                         strlen(str)));
    testrun(1 == ov_node_count(session->description->media.formats));
    testrun(9 == session->description->media.port);
    testrun(0 == session->description->media.port2);
    str = "IN";
    testrun(0 == strncmp(session->description->connection->nettype, str,
                         strlen(str)));
    str = "IP4";
    testrun(0 == strncmp(session->description->connection->addrtype, str,
                         strlen(str)));
    str = "0.0.0.0";
    testrun(0 == strncmp(session->description->connection->address, str,
                         strlen(str)));
    testrun(ov_sdp_is_sendrecv(session->description));
    str = "maxplaybackrate=48000;stereo=1;useinbandfec=1";
    testrun(0 ==
            strncmp(ov_sdp_get_fmtp(session->description,
                                    session->description->media.formats->value),
                    str, strlen(str)));
    str = "opus/48000/2";
    testrun(0 == strncmp(ov_sdp_get_rtpmap(
                             session->description,
                             session->description->media.formats->value),
                         str, strlen(str)));

    str = "eb6f342865269bb691cce2c73f27d836";
    testrun(0 == strncmp(ov_sdp_attribute_get(session->description->attributes,
                                              "ice-pwd"),
                         str, strlen(str)));

    str = "eb8dd7cb";
    testrun(0 == strncmp(ov_sdp_attribute_get(session->description->attributes,
                                              "ice-ufrag"),
                         str, strlen(str)));

    str = "0";
    testrun(0 == strncmp(ov_sdp_attribute_get(session->description->attributes,
                                              "mid"),
                         str, strlen(str)));

    str = "{267c6307-3c24-4762-85e8-c8e8e8346fcf} "
          "{1cc30fae-3974-4671-a210-5788043d2259}";
    testrun(0 == strncmp(ov_sdp_attribute_get(session->description->attributes,
                                              "msid"),
                         str, strlen(str)));

    str = "active";
    testrun(0 == strncmp(ov_sdp_attribute_get(session->description->attributes,
                                              "setup"),
                         str, strlen(str)));

    str = "3835337359 cname:{d5014593-8812-4140-9535-1ca252a3dc10}";
    testrun(0 == strncmp(ov_sdp_attribute_get(session->description->attributes,
                                              "ssrc"),
                         str, strlen(str)));

    testrun(
        ov_sdp_attribute_is_set(session->description->attributes, "rtcp-mux"));

    testrun(session->description->attributes);

    // ov_buffer_dump(stdout, sess->buffer);
    session = ov_sdp_session_free(session);

    /*
     *      TBD add negative testing (wrong order / value)
     */

    return testrun_log_success();
}

int check_create_masked_list(void) {

    ov_sdp_list *list = NULL;

    char *next = NULL;
    char *string = "e=a@mail\r\n"
                   "e=b@mail\r\n"
                   "e=c@mail\r\n"
                   "e=d@mail\r\n"
                   "e=e@mail\r\n"
                   "e=f@mail\r\n"
                   "x=abc\r\n";

    ov_buffer *buffer = ov_buffer_from_string(string);
    testrun(buffer);
    testrun(buffer->length == strlen(string));

    testrun(create_masked_list(&list, (char *)buffer->start, buffer->length,
                               &next, 'e', ov_sdp_is_email));

    testrun(list);
    testrun(6 == ov_node_count(list));
    testrun(next);
    testrun('x' == next[0]);

    buffer = ov_buffer_free(buffer);
    list = ov_sdp_list_free(list);

    return testrun_log_success();
}

int check_parsed_values(void) {

#define SDP_HEAD "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\n"

    ov_sdp_session *session = NULL;
    char *string = NULL;
    const char *sdp = NULL;

    /* ------------------------------------------------------------------
     * Each e= and p= line but the last one kept the \r of its line.
     * (The tests above compare with strncmp of the length expected.)
     * ------------------------------------------------------------------ */

    sdp = SDP_HEAD "e=a@b.c\r\ne=d@e.f\r\ne=g@h.i\r\n"
                   "p=+1 617 555-6011\r\np=+1 617 555-6012\r\nt=0 0\r\n";

    testrun(ov_sdp_validate(sdp, strlen(sdp)));
    session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);

    testrun(session->email);
    testrun(0 == strcmp(session->email->value, "a@b.c"));
    ov_sdp_list *item = ov_node_next(session->email);
    testrun(item);
    testrun(0 == strcmp(item->value, "d@e.f"));
    item = ov_node_next(item);
    testrun(item);
    testrun(0 == strcmp(item->value, "g@h.i"));

    testrun(session->phone);
    testrun(0 == strcmp(session->phone->value, "+1 617 555-6011"));
    item = ov_node_next(session->phone);
    testrun(item);
    testrun(0 == strcmp(item->value, "+1 617 555-6012"));

    // ... and so the session could not be written, or with \r\r\n
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, sdp));
    string = ov_data_pointer_free(string);
    session = ov_sdp_session_free(session);

    /* ------------------------------------------------------------------
     * Ports: the result of strtol was stored to 16 bit
     * ------------------------------------------------------------------ */

    const char *no_port[] = {"99999",   "65536",   "-1",       "+5",
                             "5000/-2", "5000/+2", "5000/0",   "5000/",
                             "/2",      "5000/99999", "5000/02", "0x10",
                             "500000"};

    for (size_t i = 0; i < sizeof(no_port) / sizeof(no_port[0]); i++) {

        char buffer[256] = {0};
        snprintf(buffer, sizeof(buffer),
                 SDP_HEAD "t=0 0\r\nm=audio %s RTP/AVP 0\r\n", no_port[i]);

        if (ov_sdp_validate(buffer, strlen(buffer))) {
            fprintf(stderr, "valid with port %s\n", no_port[i]);
            testrun(false);
        }

        session = ov_sdp_parse(buffer, strlen(buffer));

        if (session) {
            fprintf(stderr, "parsed with port %s\n", no_port[i]);
            testrun(false);
        }
    }

    sdp = SDP_HEAD "t=0 0\r\nm=audio 65535/2 RTP/AVP 0\r\n"
                   "m=video 0 RTP/AVP 31\r\n";

    testrun(ov_sdp_validate(sdp, strlen(sdp)));
    session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);
    testrun(session->description);
    testrun(65535 == session->description->media.port);
    testrun(2 == session->description->media.port2);
    ov_sdp_description *second = ov_node_next(session->description);
    testrun(second);
    testrun(0 == second->media.port);
    testrun(0 == second->media.port2);

    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, sdp));
    string = ov_data_pointer_free(string);
    session = ov_sdp_session_free(session);

    /* ------------------------------------------------------------------
     * Numbers of 64 bit: above INT64_MAX they were INT64_MAX, with a
     * sign they were numbers
     * ------------------------------------------------------------------ */

    sdp = "v=0\r\no=- 18446744073709551615 9223372036854775808 IN IP4 "
          "1.2.3.4\r\ns=x\r\nt=0 0\r\n";

    testrun(ov_sdp_validate(sdp, strlen(sdp)));
    session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);
    testrun(UINT64_MAX == session->origin.id);
    testrun(9223372036854775808ULL == session->origin.version);

    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, sdp));
    string = ov_data_pointer_free(string);
    session = ov_sdp_session_free(session);

    const char *no_number[] = {"18446744073709551616",
                               "99999999999999999999999", "-5", "+5"};

    for (size_t i = 0; i < sizeof(no_number) / sizeof(no_number[0]); i++) {

        char buffer[256] = {0};
        snprintf(buffer, sizeof(buffer),
                 "v=0\r\no=- %s 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n",
                 no_number[i]);

        session = ov_sdp_parse(buffer, strlen(buffer));

        if (session) {
            fprintf(stderr, "parsed with id %s\n", no_number[i]);
            testrun(false);
        }

        snprintf(buffer, sizeof(buffer),
                 "v=0\r\no=- 1 %s IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n",
                 no_number[i]);

        testrun(!ov_sdp_parse(buffer, strlen(buffer)));
    }

    /* ------------------------------------------------------------------
     * What is parsed is valid, and can be written
     * ------------------------------------------------------------------ */

    // a start time of less than 10 digits was parsed, but never written
    sdp = SDP_HEAD "t=5 0\r\n";
    testrun(!ov_sdp_validate(sdp, strlen(sdp)));
    testrun(!ov_sdp_parse(sdp, strlen(sdp)));

    // the name of a session is text: this one was parsed, but not valid
    sdp = "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=SDP Seminar\r\nt=0 0\r\n";
    testrun(ov_sdp_validate(sdp, strlen(sdp)));
    session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);
    testrun(0 == strcmp(session->name, "SDP Seminar"));
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, sdp));
    string = ov_data_pointer_free(string);
    session = ov_sdp_session_free(session);

#undef SDP_HEAD

    return testrun_log_success();
}

int check_fuzz_findings(void) {

    ov_sdp_session *session = NULL;

    char *valid = "v=0\r\n"
                  "o=- 0 0 IN IP4 127.0.0.1\r\n"
                  "s=-\r\n"
                  "u=http://openvocs.org/sdp\r\n"
                  "t=0 0\r\n";

    session = ov_sdp_parse(valid, strlen(valid));
    testrun(session);
    session = ov_sdp_session_free(session);

    /* A 0 within the input: all behind it was not looked at, the address
     * "127-\0\0\0\0\0" was parsed as "127-". ov_sdp_validate refused it. */

    char with_zero[] = "v=0\r\n"
                       "o=- 0 0 IN IP4 127-00000\r\n"
                       "s=-\r\n"
                       "t=0 0\r\n";

    char *zero = strstr(with_zero, "00000");
    testrun(zero);
    memset(zero, 0, 5);

    testrun(!ov_sdp_validate(with_zero, sizeof(with_zero) - 1));
    testrun(NULL == ov_sdp_parse(with_zero, sizeof(with_zero) - 1));

    /* An uri with a space was parsed to a session which could not be
     * written. */

    char *uri_with_space = "v=0\r\n"
                           "o=- 0 0 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "u=http://openvocs.org/sdp (not an uri)\r\n"
                           "t=0 0\r\n";

    testrun(NULL == ov_sdp_parse(uri_with_space, strlen(uri_with_space)));

    // ... as was one with a CR within the line

    char *uri_with_cr = "v=0\r\n"
                        "o=- 0 0 IN IP4 127.0.0.1\r\n"
                        "s=-\r\n"
                        "u=http://openvocs.org/\rsdp\r\n"
                        "t=0 0\r\n";

    testrun(NULL == ov_sdp_parse(uri_with_cr, strlen(uri_with_cr)));

    /* The name of the origin was not checked: a name which is no UTF-8
     * was parsed, but neither valid nor to be written. */

    char *name = "v=0\r\n"
                 "o=\xff\xff 0 0 IN IP4 127.0.0.1\r\n"
                 "s=-\r\n"
                 "t=0 0\r\n";

    testrun(!ov_sdp_validate(name, strlen(name)));
    testrun(NULL == ov_sdp_parse(name, strlen(name)));

    /* A connection of a media description, as last line and without a
     * space: the search for the space ran 2 bytes behind the line, which
     * is behind the buffer (seen with AddressSanitizer). */

    char *connection = "v=0\r\n"
                       "o=- 0 0 IN IP4 127.0.0.1\r\n"
                       "s=-\r\n"
                       "t=0 0\r\n"
                       "m=audio 9 RTP/AVP 0\r\n"
                       "c=RTP/AVPhost\r\n";

    // a heap buffer of exactly the size of the input
    size_t length = strlen(connection);
    char *exact = malloc(length);
    testrun(exact);
    memcpy(exact, connection, length);

    testrun(!ov_sdp_validate(exact, length));
    testrun(NULL == ov_sdp_parse(exact, length));

    free(exact);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

/* The functions of the parser write to the buffer they parse: each call
 * gets a copy of the line within buf (which MUST be an array). */
#define COPY_LINE(x)                                                           \
    (memset(buf, 0, sizeof(buf)), memcpy(buf, x, strlen(x)), buf), strlen(x)

static bool match_any_content(const char *start, uint64_t length) {

    if (start || length) { /* unused */
    }
    return true;
}

/*----------------------------------------------------------------------------*/

int check_masked_connections(void) {

    char buf[256] = {0};

    /* connection of the origin */

    ov_sdp_connection connection = {0};

    testrun(masked_session_connection(&connection,
                                      COPY_LINE("IN IP4 1.2.3.4\r\n")));
    testrun(0 == strcmp(connection.nettype, "IN"));
    testrun(0 == strcmp(connection.addrtype, "IP4"));
    testrun(0 == strcmp(connection.address, "1.2.3.4"));

    testrun(masked_session_connection(&connection, COPY_LINE("1 2 3\r\n")));
    testrun(0 == strcmp(connection.nettype, "1"));
    testrun(0 == strcmp(connection.addrtype, "2"));
    testrun(0 == strcmp(connection.address, "3"));

    testrun(!masked_session_connection(NULL, COPY_LINE("IN IP4 1.2.3.4\r\n")));
    testrun(!masked_session_connection(&connection, NULL, 16));
    testrun(!masked_session_connection(&connection, buf, 6));

    const char *invalid[] = {
        "IN IP4 1.2.3.4\n\n", "IN IP4 1.2.3.4\r\r", "INIP41.2.3.4\r\n",
        "IN IP41.2.3.4\r\n",  "I/N IP4 1.2.3.4\r\n", "IN I:P4 1.2.3.4\r\n",
        "IN IP4 1.2 3.4\r\n", "IN IP4 \r\n",         " IP4 1.2.3.4\r\n",
        "IN  1.2.3.4\r\n",    "IN IP4 1.2.3.4\t\r\n"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        testrun(!masked_session_connection(&connection, COPY_LINE(invalid[i])));

    /* c= lines */

    ov_sdp_connection *head = NULL;
    ov_sdp_connection *tail = NULL;

    testrun(create_masked_connection(&head, &tail,
                                     COPY_LINE("c=IN IP4 1.2.3.4\r\n"), true));
    testrun(head);
    testrun(head == tail);
    testrun(0 == strcmp(head->nettype, "IN"));
    testrun(0 == strcmp(head->addrtype, "IP4"));
    testrun(0 == strcmp(head->address, "1.2.3.4"));

    // appended, with and without the tail of the list
    char second[64] = "c=IN IP6 ::1\r\n";
    testrun(create_masked_connection(&head, &tail, second, strlen(second), true));
    testrun(2 == ov_node_count(head));
    testrun(tail == ov_node_next(head));
    testrun(0 == strcmp(tail->addrtype, "IP6"));
    testrun(0 == strcmp(tail->address, "::1"));

    char third[64] = "x y z\r\n";
    testrun(create_masked_connection(&head, NULL, third, strlen(third), false));
    testrun(3 == ov_node_count(head));
    ov_sdp_connection *last = ov_node_get(head, 3);
    testrun(last);
    testrun(0 == strcmp(last->nettype, "x"));
    testrun(0 == strcmp(last->addrtype, "y"));
    testrun(0 == strcmp(last->address, "z"));

    head = ov_sdp_connection_free(head);
    tail = NULL;

    testrun(!create_masked_connection(NULL, &tail,
                                      COPY_LINE("c=IN IP4 1.2.3.4\r\n"), true));
    testrun(!create_masked_connection(&head, &tail, NULL, 18, true));
    testrun(!create_masked_connection(&head, &tail, buf, 6, true));

    const char *invalid_lines[] = {
        "x=IN IP4 1.2.3.4\r\n",  "c:IN IP4 1.2.3.4\r\n", "c=IN IP4 1.2.3.4\n\n",
        "c=IN IP4 1.2.3.4\r\r",  "c=INIP41.2.3.4\r\n",   "c=IN IP41.2.3.4\r\n",
        "c=I/N IP4 1.2.3.4\r\n", "c=IN I:P 1.2.3.4\r\n", "c=IN IP4 1.2 3.4\r\n",
        "c=IN IP4 \r\n",         "c= IP4 1.2.3.4\r\n",   "c=IN  1.2.3.4\r\n"};

    for (size_t i = 0; i < sizeof(invalid_lines) / sizeof(invalid_lines[0]);
         i++) {

        testrun(!create_masked_connection(&head, &tail,
                                          COPY_LINE(invalid_lines[i]), true));
        testrun(NULL == head);
        testrun(NULL == tail);
    }

    // the intro is no part of the net type
    testrun(!create_masked_connection(&head, &tail,
                                      COPY_LINE("c=IN IP4 1.2.3.4\r\n"), false));
    testrun(NULL == head);

    /* o= */

    ov_sdp_session *session = ov_sdp_session_create();
    DefaultSession *d = AS_DEFAULT_SESSION(session);
    testrun(d);

    char origin[128] = "o=jdoe 2890844526 18446744073709551615 IN IP4 "
                       "10.47.16.5\r\n";

    testrun(mask_origin(d, origin, strlen(origin)));
    testrun(0 == strcmp(session->origin.name, "jdoe"));
    testrun(2890844526 == session->origin.id);
    testrun(UINT64_MAX == session->origin.version);
    testrun(0 == strcmp(session->origin.connection.nettype, "IN"));
    testrun(0 == strcmp(session->origin.connection.addrtype, "IP4"));
    testrun(0 == strcmp(session->origin.connection.address, "10.47.16.5"));

    testrun(!mask_origin(NULL, COPY_LINE("o=- 1 2 IN IP4 1.2.3.4\r\n")));
    testrun(!mask_origin(d, NULL, 24));
    testrun(!mask_origin(d, buf, 10));

    const char *invalid_origin[] = {
        "x=- 1 2 IN IP4 1.2.3.4\r\n",
        "o:- 1 2 IN IP4 1.2.3.4\r\n",
        "o=-12INIP41.2.3.4\r\n",
        "o= 1 2 IN IP4 1.2.3.4\r\n",
        "o=- 12INIP41.2.3.4\r\n",
        "o=- x 2 IN IP4 1.2.3.4\r\n",
        "o=- -1 2 IN IP4 1.2.3.4\r\n",
        "o=- 18446744073709551616 2 IN IP4 1.2.3.4\r\n",
        "o=-  2 IN IP4 1.2.3.4\r\n",
        "o=- 1 2INIP41.2.3.4\r\n",
        "o=- 1 x IN IP4 1.2.3.4\r\n",
        "o=- 1 +2 IN IP4 1.2.3.4\r\n",
        "o=- 1 18446744073709551616 IN IP4 1.2.3.4\r\n",
        "o=- 1  IN IP4 1.2.3.4\r\n",
        "o=- 1 2 INIP41.2.3.4\r\n",
        "o=- 1 2 IN IP4\r\n",
        "o=- 1 2 I/N IP4 1.2.3.4\r\n",
        "o=- 1 2 IN IP4 1.2.3.4 5\r\n",
        "o=- 1 2 IN IP4 1.2.3.4\n\n",
    };

    for (size_t i = 0; i < sizeof(invalid_origin) / sizeof(invalid_origin[0]);
         i++)
        testrun(!mask_origin(d, COPY_LINE(invalid_origin[i])));

    // nothing of the buffers above is left in use
    memset(&session->origin, 0, sizeof(session->origin));
    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_masked_lists(void) {

    char buf[512] = {0};
    char *next = NULL;

    /* nodes */

    void *first = NULL;
    void *end = NULL;
    ov_sdp_list n1 = {0};
    ov_sdp_list n2 = {0};

    testrun(!sdp_node_append(NULL, &end, &n1));
    testrun(!sdp_node_append(&first, NULL, &n1));
    testrun(!sdp_node_append(&first, &end, NULL));
    testrun(NULL == first);
    testrun(sdp_node_append(&first, &end, &n1));
    testrun((first == &n1) && (end == &n1));
    testrun(sdp_node_append(&first, &end, &n2));
    testrun((first == &n1) && (end == &n2));
    testrun(ov_node_next(&n1) == &n2);
    testrun(ov_node_prev(&n2) == &n1);

    ov_sdp_list *head = NULL;
    ov_sdp_list *tail = NULL;

    testrun(NULL == append_list_node(NULL, &tail));
    testrun(NULL == append_list_node(&head, NULL));
    testrun(NULL == head);

    ov_sdp_list *node = append_list_node(&head, &tail);
    testrun(node);
    testrun((head == node) && (tail == node));
    node = append_list_node(&head, &tail);
    testrun(node);
    testrun((head != node) && (tail == node));
    testrun(2 == ov_node_count(head));
    head = ov_sdp_list_free(head);
    tail = NULL;

    /* e= p= */

    const char *emails = "e=a@mail\r\ne=b@mail\r\nt=0 0\r\n";

    testrun(create_masked_list(&head, COPY_LINE(emails), &next, 'e',
                               ov_sdp_is_email));
    testrun(2 == ov_node_count(head));
    testrun(0 == strcmp(head->value, "a@mail"));
    testrun(0 == strcmp(((ov_sdp_list *)ov_node_next(head))->value, "b@mail"));
    testrun(next == buf + 20);
    head = ov_sdp_list_free(head);

    // the list is the end of the input
    testrun(create_masked_list(&head, (memcpy(buf, emails, 28), buf), 20, &next,
                               'e', ov_sdp_is_email));
    testrun(2 == ov_node_count(head));
    testrun(next == buf + 20);
    head = ov_sdp_list_free(head);

    testrun(!create_masked_list(NULL, COPY_LINE(emails), &next, 'e',
                                ov_sdp_is_email));
    testrun(!create_masked_list(&head, NULL, 20, &next, 'e', ov_sdp_is_email));
    testrun(!create_masked_list(&head, buf, 4, &next, 'e', ov_sdp_is_email));
    testrun(
        !create_masked_list(&head, COPY_LINE(emails), NULL, 'e', ov_sdp_is_email));
    testrun(!create_masked_list(&head, COPY_LINE(emails), &next, 'e', NULL));
    testrun(!create_masked_list(&head, COPY_LINE(emails), &next, 'p',
                                ov_sdp_is_email));
    testrun(!create_masked_list(&head, COPY_LINE("e:a@mail\r\n"), &next, 'e',
                                ov_sdp_is_email));
    testrun(NULL == head);

    // nothing is left of a list with an invalid line
    testrun(!create_masked_list(&head, COPY_LINE("e=a@mail\r\ne=b mail\r\n"),
                                &next, 'e', ov_sdp_is_email));
    testrun(NULL == head);
    testrun(!create_masked_list(&head, COPY_LINE("e=a@mail\r\ne=b@mail"), &next,
                                'e', ov_sdp_is_email));
    testrun(NULL == head);
    testrun(!create_masked_list(&head, COPY_LINE("e=a@mail\r\ne=\r\nt=0 0\r\n"),
                                &next, 'e', match_any_content));
    testrun(NULL == head);

    /* b= */

    ov_dict *dict = NULL;
    const char *bandwidth = "b=AS:64\r\nb=X-YZ:128\r\nb=CT:0\r\nt=0 0\r\n";

    testrun(create_bandwith_dict(&dict, COPY_LINE(bandwidth), &next));
    testrun(dict);
    testrun(3 == ov_dict_count(dict));
    testrun(ov_dict_is_set(dict, "AS"));
    testrun(ov_dict_is_set(dict, "CT"));
    testrun(64 == (intptr_t)ov_dict_get(dict, "AS"));
    testrun(128 == (intptr_t)ov_dict_get(dict, "X-YZ"));
    testrun(0 == (intptr_t)ov_dict_get(dict, "CT"));
    testrun(next == buf + strlen(bandwidth) - 7);
    dict = ov_sdp_bandwidth_free(dict);

    testrun(!create_bandwith_dict(NULL, COPY_LINE(bandwidth), &next));
    testrun(!create_bandwith_dict(&dict, NULL, 20, &next));
    testrun(!create_bandwith_dict(&dict, buf, 4, &next));
    testrun(!create_bandwith_dict(&dict, COPY_LINE(bandwidth), NULL));
    testrun(NULL == dict);

    const char *invalid_bandwidth[] = {
        "x=AS:64\r\n",
        "b:AS:64\r\n",
        "b=AS64\r\n",
        "b=AS:\r\n",
        "b=:64\r\n",
        "b=AS:x\r\n",
        "b=AS:-64\r\n",
        "b=A S:64\r\n",
        "b=AS:64",
        "b=AS:9223372036854775808\r\n",
        "b=AS:18446744073709551616\r\n",
        "b=AS:64\r\nb=CT\r\n",
        "b=AS:64\r\nb=CT:128",
        // one value per type, a second one would replace the first
        "b=AS:1\r\nb=AS:2\r\n",
        "b=AS:1\r\nb=CT:2\r\nb=AS:1\r\n",
    };

    for (size_t i = 0;
         i < sizeof(invalid_bandwidth) / sizeof(invalid_bandwidth[0]); i++) {

        dict = (ov_dict *)buf;
        testrun(
            !create_bandwith_dict(&dict, COPY_LINE(invalid_bandwidth[i]), &next));
        testrun(NULL == dict);
    }

    // the highest value of a bandwidth
    testrun(create_bandwith_dict(
        &dict, COPY_LINE("b=AS:9223372036854775807\r\n"), &next));
    testrun(INTPTR_MAX == (intptr_t)ov_dict_get(dict, "AS"));
    dict = ov_sdp_bandwidth_free(dict);

    /* a= */

    const char *attributes = "a=recvonly\r\na=rtpmap:0 PCMU/8000\r\n"
                             "a=x:y:z\r\nm=audio";

    testrun(create_masked_attributes(&head, COPY_LINE(attributes), &next));
    testrun(3 == ov_node_count(head));
    node = head;
    testrun(0 == strcmp(node->key, "recvonly"));
    testrun(NULL == node->value);
    node = ov_node_next(node);
    testrun(0 == strcmp(node->key, "rtpmap"));
    testrun(0 == strcmp(node->value, "0 PCMU/8000"));
    node = ov_node_next(node);
    testrun(0 == strcmp(node->key, "x"));
    testrun(0 == strcmp(node->value, "y:z"));
    testrun(next == buf + strlen(attributes) - 7);
    head = ov_sdp_list_free(head);

    testrun(!create_masked_attributes(NULL, COPY_LINE(attributes), &next));
    testrun(!create_masked_attributes(&head, NULL, 20, &next));
    testrun(!create_masked_attributes(&head, buf, 4, &next));
    testrun(!create_masked_attributes(&head, COPY_LINE(attributes), NULL));
    testrun(NULL == head);

    const char *invalid_attributes[] = {
        "b=recvonly\r\n",
        "a:recvonly\r\n",
        "a=recvonly",
        "a=recvonly\n\n",
        "a=recv only\r\n",
        "a=rtp map:0 PCMU/8000\r\n",
        "a=:0 PCMU/8000\r\n",
        "a=rtpmap:\r\n",
        "a=rtpmap:0\rPCMU\r\n",
        "a=recvonly\r\na=send only\r\n",
        "a=recvonly\r\na=rtpmap:0 PCMU/8000\r\na=sendonly",
    };

    for (size_t i = 0;
         i < sizeof(invalid_attributes) / sizeof(invalid_attributes[0]); i++) {

        testrun(!create_masked_attributes(
            &head, COPY_LINE(invalid_attributes[i]), &next));
        testrun(NULL == head);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_masked_time(void) {

    char buf[512] = {0};
    char *next = NULL;

    ov_sdp_time *head = NULL;

    const char *time = "t=0 0\r\n"
                       "r=7d 1h 0 25h\r\n"
                       "r=604800 3600 0\r\n"
                       "t=3034423619 3042462419\r\n"
                       "z=2882844526 -1h 2898848070 0\r\n"
                       "a=x\r\n";

    testrun(create_masked_time(&head, COPY_LINE(time), &next));
    testrun(next == buf + strlen(time) - 5);

    // the last line is terminated by the caller, as the parser does
    next[-1] = 0;
    next[-2] = 0;

    testrun(2 == ov_node_count(head));

    testrun(0 == head->start);
    testrun(0 == head->stop);
    testrun(NULL == head->zone);
    testrun(2 == ov_node_count(head->repeat));
    testrun(0 == strcmp(head->repeat->key, "7d"));
    testrun(0 == strcmp(head->repeat->value, "1h 0 25h"));

    ov_sdp_list *node = ov_node_next(head->repeat);
    testrun(0 == strcmp(node->key, "604800"));
    testrun(0 == strcmp(node->value, "3600 0"));

    ov_sdp_time *second = ov_node_next(head);
    testrun(3034423619 == second->start);
    testrun(3042462419 == second->stop);
    testrun(NULL == second->repeat);
    testrun(2 == ov_node_count(second->zone));
    testrun(0 == strcmp(second->zone->key, "2882844526"));
    testrun(0 == strcmp(second->zone->value, "-1h"));
    node = ov_node_next(second->zone);
    testrun(0 == strcmp(node->key, "2898848070"));
    testrun(0 == strcmp(node->value, "0"));

    head = ov_sdp_time_free(head);

    // the time is the end of the input
    testrun(create_masked_time(&head, COPY_LINE("t=0 0\r\n"), &next));
    testrun(next == buf + 7);
    testrun(1 == ov_node_count(head));
    head = ov_sdp_time_free(head);

    // z= ends the time
    const char *zone = "t=0 0\r\nz=2882844526 -1h\r\nt=0 0\r\n";
    testrun(create_masked_time(&head, COPY_LINE(zone), &next));
    testrun(next == buf + strlen(zone) - 7);
    testrun(1 == ov_node_count(head));
    testrun(1 == ov_node_count(head->zone));
    head = ov_sdp_time_free(head);

    testrun(!create_masked_time(NULL, COPY_LINE(time), &next));
    testrun(!create_masked_time(&head, NULL, 20, &next));
    testrun(!create_masked_time(&head, buf, 6, &next));
    testrun(!create_masked_time(&head, COPY_LINE(time), NULL));
    testrun(NULL == head);

    const char *invalid[] = {
        "x=0 0\r\n",
        "t:0 0\r\n",
        "t=0 0\n\n",
        "t=00\r\n\r\n",
        "t=1 0\r\n",
        "t=0 1\r\n",
        "t=0 0 \r\n",
        "t=x 0\r\n",
        "t=0 x\r\n",
        "t=18446744073709551616 0\r\n",
        "t=0 18446744073709551616\r\n",
        "t=0 0\r\nt=0\r\n",
        "t=0 0\r\nr=7d 1h 0",
        "t=0 0\r\nr=7d\r\n",
        "t=0 0\r\nr=7d 1h\r\n",
        "t=0 0\r\nr=7x 1h 0\r\n",
        "t=0 0\r\nr=7d 1x 0\r\n",
        "t=0 0\r\nr=7d 1h 0x\r\n",
        "t=0 0\r\nr=7d 1h 0 -1h\r\n",
        "t=0 0\r\nr=7d 1h 0\r\nr=7d 1h\r\n",
        "t=0 0\r\nz=2882844526 -1h",
        "t=0 0\r\nz=2882844526\r\n",
        "t=0 0\r\nz=288284452 -1h\r\n",
        "t=0 0\r\nz=2882844526 -1x\r\n",
        "t=0 0\r\nz=2882844526 -1x 2898848070 0\r\n",
        "t=0 0\r\nz=2882844526 -1h 2898848070\r\n",
        "t=0 0\r\nz=2882844526 -1h 289884807 0\r\n",
        "t=0 0\r\nr=7d 1h 0\r\nt=0 0\r\nz=2882844526 1x\r\n",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(!create_masked_time(&head, COPY_LINE(invalid[i]), &next));
        testrun(NULL == head);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_masked_descriptions(void) {

    char buf[512] = {0};
    char *next = NULL;

    /* m= */

    ov_sdp_description *desc = ov_sdp_description_create();
    testrun(desc);

    const char *media = "m=audio 49170/2 RTP/AVP 0 8 101\r\ni=x\r\n";

    testrun(masked_media(desc, COPY_LINE(media), &next));
    testrun(next == buf + strlen(media) - 5);
    testrun(0 == strcmp(desc->media.name, "audio"));
    testrun(49170 == desc->media.port);
    testrun(2 == desc->media.port2);
    testrun(0 == strcmp(desc->media.protocol, "RTP/AVP"));
    testrun(3 == ov_node_count(desc->media.formats));
    testrun(0 == strcmp(desc->media.formats->value, "0"));
    testrun(0 == strcmp(
                     ((ov_sdp_list *)ov_node_get(desc->media.formats, 2))->value,
                     "8"));
    testrun(0 == strcmp(
                     ((ov_sdp_list *)ov_node_get(desc->media.formats, 3))->value,
                     "101"));
    desc = ov_sdp_description_free(desc);

    desc = ov_sdp_description_create();
    testrun(masked_media(desc, COPY_LINE("m=1 0 1 1\r\n"), &next));
    testrun(next == buf + 11);
    testrun(0 == desc->media.port);
    testrun(0 == desc->media.port2);
    testrun(1 == ov_node_count(desc->media.formats));

    testrun(!masked_media(NULL, COPY_LINE(media), &next));
    testrun(!masked_media(desc, NULL, 20, &next));
    testrun(!masked_media(desc, buf, 10, &next));
    testrun(!masked_media(desc, COPY_LINE(media), NULL));
    desc = ov_sdp_description_free(desc);

    const char *invalid_media[] = {
        "a=audio 1 udp 0\r\n",       "m:audio 1 udp 0\r\n",
        "m=audio 1 udp 0",           "m=audio1udp0\r\n",
        "m=audio 1udp0\r\n",         "m=audio 1 udp0\r\n",
        "m=audio 1 udp \r\n",        "m= 1 udp 0\r\n",
        "m=au/dio 1 udp 0\r\n",      "m=audio 65536 udp 0\r\n",
        "m=audio 1/0 udp 0\r\n",     "m=audio -1 udp 0\r\n",
        "m=audio x udp 0\r\n",       "m=audio 1 u:dp 0\r\n",
        "m=audio 1 udp 0 8/ 101\r\n", "m=audio 1 udp 0 8 10/1\r\n",
        "m=audio 1 udp 0 8 \r\n",    "m=audio 1/65536 udp 0\r\n"};

    for (size_t i = 0; i < sizeof(invalid_media) / sizeof(invalid_media[0]);
         i++) {

        desc = ov_sdp_description_create();
        testrun(desc);
        testrun(!masked_media(desc, COPY_LINE(invalid_media[i]), &next));
        desc = ov_sdp_description_free(desc);
    }

    /* m= with the lines of it */

    const char *block = "m=audio 49170 RTP/AVP 0\r\n"
                        "i=title\r\n"
                        "c=IN IP4 1.2.3.4\r\n"
                        "c=IN IP6 ::1\r\n"
                        "b=AS:64\r\n"
                        "b=CT:128\r\n"
                        "k=prompt\r\n"
                        "a=recvonly\r\n"
                        "a=rtpmap:0 PCMU/8000\r\n"
                        "m=video 9 udp 99\r\n"
                        "m=text 10/3 udp t\r\n"
                        "k=clear:x\r\n"
                        "x=";

    ov_sdp_description *head = NULL;

    testrun(create_masked_descriptions(&head, COPY_LINE(block), &next));
    testrun(next == buf + strlen(block) - 2);
    testrun(3 == ov_node_count(head));

    testrun(0 == strcmp(head->media.name, "audio"));
    testrun(0 == strcmp(head->info, "title"));
    testrun(2 == ov_node_count(head->connection));
    testrun(0 == strcmp(head->connection->address, "1.2.3.4"));
    testrun(0 == strcmp(
                     ((ov_sdp_connection *)ov_node_next(head->connection))->address,
                     "::1"));
    testrun(2 == ov_dict_count(head->bandwidth));
    testrun(64 == (intptr_t)ov_dict_get(head->bandwidth, "AS"));
    testrun(128 == (intptr_t)ov_dict_get(head->bandwidth, "CT"));
    testrun(0 == strcmp(head->key, "prompt"));
    testrun(2 == ov_node_count(head->attributes));
    testrun(0 == strcmp(head->attributes->key, "recvonly"));
    testrun(NULL == head->attributes->value);

    ov_sdp_description *video = ov_node_next(head);
    testrun(0 == strcmp(video->media.name, "video"));
    testrun(9 == video->media.port);
    testrun(NULL == video->info);
    testrun(NULL == video->key);
    testrun(NULL == video->connection);
    testrun(NULL == video->bandwidth);
    testrun(NULL == video->attributes);

    ov_sdp_description *text = ov_node_next(video);
    testrun(0 == strcmp(text->media.name, "text"));
    testrun(10 == text->media.port);
    testrun(3 == text->media.port2);
    testrun(0 == strcmp(text->key, "clear:x"));

    head = ov_sdp_description_free(head);

    // each of the lines MAY be the last one of the input
    size_t length = strlen(block) - 2;

    for (size_t len = 11; len <= length; len++) {

        memset(buf, 0, sizeof(buf));
        memcpy(buf, block, len);

        bool expect = ('\n' == block[len - 1]);

        testrun(expect == create_masked_descriptions(&head, buf, len, &next));

        if (expect) {
            testrun(head);
            testrun(next == buf + len);
        } else {
            testrun(NULL == head);
        }

        head = ov_sdp_description_free(head);
    }

    testrun(!create_masked_descriptions(&head, NULL, 25, &next));
    testrun(!create_masked_descriptions(&head, COPY_LINE(block), NULL));
    testrun(!create_masked_descriptions(&head, buf, 10, &next));
    testrun(!create_masked_descriptions(
        &head, COPY_LINE("a=audio 49170 RTP/AVP 0\r\n"), &next));
    testrun(NULL == head);

    const char *invalid[] = {
        "m=audio 49170 RTP/AVP\r\n",
        "m=audio 1 udp 0\r\ni=ti\rtle\r\n",
        "m=audio 1 udp 0\r\nc=IN IP4\r\n",
        "m=audio 1 udp 0\r\nc=IN IP4 1.2.3.4\r\nc=IN IP4 1 2\r\n",
        "m=audio 1 udp 0\r\nb=AS:x\r\n",
        "m=audio 1 udp 0\r\nb=AS:64\r\nb=CT\r\n",
        "m=audio 1 udp 0\r\nb=AS:1\r\nb=AS:2\r\n",
        "m=audio 1 udp 0\r\nk=promp\r\n",
        "m=audio 1 udp 0\r\nk=prompt",
        "m=audio 1 udp 0\r\na=recv only\r\n",
        "m=audio 1 udp 0\r\na=recvonly\r\nm=video 1 udp\r\n",
        "m=audio 1 udp 0\r\nm=video 1 udp 0\r\ni=ti\rtle\r\n",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(!create_masked_descriptions(&head, COPY_LINE(invalid[i]), &next));
        testrun(NULL == head);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_session_lines(void) {

    const char *full = "v=0\r\n"
                       "o=jdoe 2890844526 2890842807 IN IP4 10.47.16.5\r\n"
                       "s=SDP Seminar\r\n"
                       "i=A Seminar on the session description protocol\r\n"
                       "u=http://www.example.com/seminars/sdp.pdf\r\n"
                       "e=j.doe@example.com (Jane Doe)\r\n"
                       "e=x@example.com\r\n"
                       "p=+1 617 555-6011\r\n"
                       "p=+49 30 1234\r\n"
                       "c=IN IP4 224.2.17.12/127\r\n"
                       "b=AS:64\r\n"
                       "b=X-YZ:128\r\n"
                       "t=2873397496 2873404696\r\n"
                       "r=7d 1h 0 25h\r\n"
                       "z=2882844526 -1h 2898848070 0\r\n"
                       "k=prompt\r\n"
                       "a=recvonly\r\n"
                       "m=audio 49170 RTP/AVP 0\r\n"
                       "m=video 51372/2 RTP/AVP 99\r\n"
                       "a=rtpmap:99 h263-1998/90000\r\n";

    const size_t size = strlen(full);

    ov_sdp_session *session = ov_sdp_parse(full, size);
    testrun(session);

    testrun(0 == session->version);
    testrun(0 == strcmp(session->name, "SDP Seminar"));
    testrun(0 == strcmp(session->info,
                        "A Seminar on the session description protocol"));
    testrun(0 == strcmp(session->uri, "http://www.example.com/seminars/sdp.pdf"));
    testrun(2 == ov_node_count(session->email));
    testrun(0 == strcmp(session->email->value, "j.doe@example.com (Jane Doe)"));
    testrun(2 == ov_node_count(session->phone));
    testrun(0 == strcmp(session->phone->value, "+1 617 555-6011"));
    testrun(1 == ov_node_count(session->connection));
    testrun(0 == strcmp(session->connection->address, "224.2.17.12/127"));
    testrun(2 == ov_dict_count(session->bandwidth));
    testrun(128 == (intptr_t)ov_dict_get(session->bandwidth, "X-YZ"));
    testrun(2873397496 == session->time->start);
    testrun(2873404696 == session->time->stop);
    testrun(0 == strcmp(session->key, "prompt"));
    testrun(1 == ov_node_count(session->attributes));
    testrun(2 == ov_node_count(session->description));

    // written as it was parsed
    char *string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, full));
    string = ov_data_pointer_free(string);
    session = ov_sdp_session_free(session);

    /* The input is parsed, if it ends with one of the lines from t= on, and
     * whenever it is valid. */

    const char *time = strstr(full, "t=");
    testrun(time);

    size_t parsed = 0;

    for (size_t len = 0; len < size; len++) {

        bool line_end = (len > 0) && ('\n' == full[len - 1]);
        bool expect = line_end && (full + len > time);

        // exact size, nothing to read behind the input
        char *exact = malloc(len + 1);
        testrun(exact);
        memcpy(exact, full, len);

        session = ov_sdp_parse(exact, len);
        testrun(expect == (NULL != session));
        testrun(expect == ov_sdp_validate(exact, len));

        if (session) {

            parsed++;

            string = ov_sdp_stringify(session, false);
            testrun(string);
            testrun(len == strlen(string));
            testrun(0 == memcmp(string, full, len));
            string = ov_data_pointer_free(string);
        }

        session = ov_sdp_session_free(session);
        free(exact);
    }

    testrun(7 == parsed);

    /* One of the lines replaced with some invalid content. */

    struct {
        const char *line;
        const char *replacement;
    } changes[] = {
        {"v=0\r\n", "v=256\r\n"},
        {"v=0\r\n", "v=x\r\n"},
        {"v=0\r\n", "v=-1\r\n"},
        {"v=0\r\n", "v=\r\n\r\n"},
        {"v=0\r\n", "x=0\r\n"},
        {"v=0\r\n", "v=0\n\r\n"},
        {"o=jdoe 2890844526", "o=j doe 2890844526"},
        {"o=jdoe 2890844526", "o=jdoe 289084452x"},
        {"o=jdoe 2890844526", "x=jdoe 2890844526"},
        {"o=jdoe 2890844526 2890842807 IN IP4 10.47.16.5\r\n", ""},
        {"s=SDP Seminar\r\n", "s=SDP\rSeminar\r\n"},
        {"s=SDP Seminar\r\n", "x=SDP Seminar\r\n"},
        {"s=SDP Seminar\r\n", ""},
        {"i=A Seminar", "i=A\rSeminar"},
        {"u=http://www", "u=http: //www"},
        {"e=x@example.com\r\n", "e=\r\n"},
        {"e=x@example.com\r\n", "e=x@example.com\r"},
        {"p=+49 30 1234\r\n", "p=x\r\n"},
        {"p=+49 30 1234\r\n", "p=+49 30 1234\r"},
        {"c=IN IP4 224", "c=IN IP4224"},
        {"c=IN IP4 224", "c=IN IP 4 224"},
        {"c=IN IP4 224.2.17.12/127\r\n",
         "c=IN IP4 224.2.17.12/127\r\nc=IN IP4 224.2.17.13/127\r\n"},
        {"b=X-YZ:128\r\n", "b=X-YZ:\r\n"},
        {"b=X-YZ:128\r\n", "b=X-YZ:128\r"},
        {"t=2873397496 2873404696\r\n", ""},
        {"t=2873397496 2873404696\r\n", "t=2873397496\r\n"},
        {"t=2873397496 2873404696\r\n", "t=287339749 2873404696\r\n"},
        {"r=7d 1h 0 25h\r\n", "r=7d 1h\r\n"},
        {"z=2882844526 -1h", "z=2882844526 -1x"},
        {"k=prompt\r\n", "k=promp\r\n"},
        {"k=prompt\r\n", "k=prompt\r\nk=prompt\r\n"},
        {"a=recvonly\r\n", "a=recv only\r\n"},
        {"a=recvonly\r\n", "a=recvonly\r\nk=prompt\r\n"},
        {"a=recvonly\r\n", "a=recvonly\r\nx=y\r\n"},
        {"m=audio 49170", "m=audio 4917x"},
        {"m=video 51372/2", "m=video 51372/0"},
        {"a=rtpmap:99", "a=rtp map:99"},
        {"a=rtpmap:99", "x=rtpmap:99"},
    };

    /* Lines which end with LF only: the same session (RFC 8866 5) */

    char lf[1024] = {0};
    size_t used = 0;
    for (const char *c = full; *c; c++)
        if ('\r' != *c) lf[used++] = *c;

    ov_sdp_session *one = ov_sdp_parse(full, strlen(full));
    ov_sdp_session *two = ov_sdp_parse(lf, used);
    testrun(one && two);
    testrun(ov_sdp_validate(lf, used));
    char *one_string = ov_sdp_stringify(one, false);
    char *two_string = ov_sdp_stringify(two, false);
    testrun(one_string && two_string);
    testrun(0 == strcmp(one_string, two_string));
    free(one_string);
    free(two_string);
    ov_sdp_session_free(one);
    ov_sdp_session_free(two);

    // an empty line is still none
    lf[used++] = '\n';
    testrun(NULL == ov_sdp_parse(lf, used));
    testrun(!ov_sdp_validate(lf, used));

    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {

        char buffer[1024] = {0};

        const char *at = strstr(full, changes[i].line);
        testrun(at);

        int len = snprintf(buffer, sizeof(buffer), "%.*s%s%s", (int)(at - full),
                           full, changes[i].replacement,
                           at + strlen(changes[i].line));

        testrun((0 < len) && ((size_t)len < sizeof(buffer)));
        testrun(NULL == ov_sdp_parse(buffer, (size_t)len));
        testrun(!ov_sdp_validate(buffer, (size_t)len));
    }

    /* Each of the optional lines left out. */

    const char *optional[] = {"i=A Seminar on the session description protocol\r\n",
                              "u=http://www.example.com/seminars/sdp.pdf\r\n",
                              "e=j.doe@example.com (Jane Doe)\r\n",
                              "e=x@example.com\r\n",
                              "p=+1 617 555-6011\r\n",
                              "p=+49 30 1234\r\n",
                              "c=IN IP4 224.2.17.12/127\r\n",
                              "b=AS:64\r\n",
                              "b=X-YZ:128\r\n",
                              "r=7d 1h 0 25h\r\n",
                              "z=2882844526 -1h 2898848070 0\r\n",
                              "k=prompt\r\n",
                              "a=recvonly\r\n",
                              "m=audio 49170 RTP/AVP 0\r\n",
                              "a=rtpmap:99 h263-1998/90000\r\n"};

    for (size_t i = 0; i < sizeof(optional) / sizeof(optional[0]); i++) {

        char buffer[1024] = {0};

        const char *at = strstr(full, optional[i]);
        testrun(at);

        int len = snprintf(buffer, sizeof(buffer), "%.*s%s", (int)(at - full),
                           full, at + strlen(optional[i]));

        testrun((0 < len) && ((size_t)len < sizeof(buffer)));

        session = ov_sdp_parse(buffer, (size_t)len);
        testrun(session);

        string = ov_sdp_stringify(session, false);
        testrun(string);
        testrun(0 == strcmp(string, buffer));
        string = ov_data_pointer_free(string);

        session = ov_sdp_session_free(session);
    }

    /* limits of the input */

    const char *plain = "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n";

    testrun(NULL == ov_sdp_parse(NULL, strlen(plain)));
    testrun(NULL == ov_sdp_parse(plain, 0));
    testrun(NULL == ov_sdp_parse(plain, 10));

    // a byte of 0 is no part of a session
    char zero[64] = {0};
    memcpy(zero, plain, strlen(plain));
    zero[30] = 0;
    testrun(NULL == ov_sdp_parse(zero, strlen(plain)));
    testrun(NULL == ov_sdp_parse(plain, strlen(plain) + 1));

    // the version is 0 (RFC 8866 5.1), as ov_sdp_validate has it
    const char *versions[] = {"1", "2", "00", "255", "256"};
    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        char other[128] = {0};
        snprintf(other, sizeof(other),
                 "v=%s\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n",
                 versions[i]);
        testrun(!ov_sdp_validate(other, strlen(other)));
        testrun(NULL == ov_sdp_parse(other, strlen(other)));
    }

    // no more than 1 MiB
    const size_t max = 1024 * 1024;
    char *large = malloc(max + 2);
    testrun(large);

    memset(large, 'x', max + 1);
    memcpy(large, plain, strlen(plain));
    memcpy(large + strlen(plain), "a=", 2);
    memcpy(large + max - 2, "\r\n", 2);

    session = ov_sdp_parse(large, max);
    testrun(session);
    testrun(session->attributes);
    testrun(max - strlen(plain) - 4 == strlen(session->attributes->key));
    session = ov_sdp_session_free(session);

    memcpy(large + max - 2, "x\r\n", 3);
    testrun(NULL == ov_sdp_parse(large, max + 1));
    free(large);

    // a session is parsed again
    session = ov_sdp_parse(full, size);
    testrun(session);
    testrun(ov_sdp_parse_session(plain, strlen(plain), session));
    testrun(0 == strcmp(session->name, "x"));
    testrun(NULL == session->info);
    testrun(NULL == session->description);
    testrun(NULL == session->email);

    // ... and is empty, when the input is invalid
    testrun(!ov_sdp_parse_session(plain, strlen(plain) - 1, session));
    testrun(NULL == session->name);
    testrun(NULL == session->time);
    testrun(!ov_sdp_parse_session(NULL, strlen(plain), session));
    testrun(!ov_sdp_parse_session(plain, 10, session));

    testrun(ov_sdp_parse_session(full, size, session));
    string = ov_sdp_stringify(session, false);
    testrun(string);
    testrun(0 == strcmp(string, full));
    string = ov_data_pointer_free(string);

    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_media_and_attribute_caps(void) {

    const char *plain = "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=x\r\nt=0 0\r\n";
    const char *media_line = "m=audio 9 RTP/AVP 0\r\n";
    const char *attr_line = "a=x:1\r\n";

    /* 1. Media description cap: OV_SDP_MAX_MEDIA succeeds, +1 fails */
    size_t cap = strlen(plain) + (OV_SDP_MAX_MEDIA + 1) * strlen(media_line) + 1;
    char *buf = malloc(cap);
    testrun(buf);

    size_t off = strlen(plain);
    memcpy(buf, plain, off);
    for (size_t i = 0; i < OV_SDP_MAX_MEDIA; i++) {
        memcpy(buf + off, media_line, strlen(media_line));
        off += strlen(media_line);
    }
    buf[off] = 0;

    testrun(ov_sdp_validate(buf, off));
    ov_sdp_session *s = ov_sdp_parse(buf, off);
    testrun(s);
    s = ov_sdp_session_free(s);

    memcpy(buf + off, media_line, strlen(media_line));
    off += strlen(media_line);
    buf[off] = 0;
    testrun(!ov_sdp_validate(buf, off));
    testrun(NULL == ov_sdp_parse(buf, off));
    free(buf);

    /* 2. Session attribute cap: OV_SDP_MAX_ATTRIBUTES succeeds, +1 fails */
    cap = strlen(plain) + (OV_SDP_MAX_ATTRIBUTES + 1) * strlen(attr_line) + 1;
    buf = malloc(cap);
    testrun(buf);

    off = strlen(plain);
    memcpy(buf, plain, off);
    for (size_t i = 0; i < OV_SDP_MAX_ATTRIBUTES; i++) {
        memcpy(buf + off, attr_line, strlen(attr_line));
        off += strlen(attr_line);
    }
    buf[off] = 0;

    testrun(ov_sdp_validate(buf, off));
    s = ov_sdp_parse(buf, off);
    testrun(s);
    s = ov_sdp_session_free(s);

    memcpy(buf + off, attr_line, strlen(attr_line));
    off += strlen(attr_line);
    buf[off] = 0;
    testrun(!ov_sdp_validate(buf, off));
    testrun(NULL == ov_sdp_parse(buf, off));
    free(buf);

    /* 3. Media attribute cap: OV_SDP_MAX_ATTRIBUTES succeeds, +1 fails */
    cap = strlen(plain) + strlen(media_line) +
          (OV_SDP_MAX_ATTRIBUTES + 1) * strlen(attr_line) + 1;
    buf = malloc(cap);
    testrun(buf);

    off = strlen(plain);
    memcpy(buf, plain, off);
    memcpy(buf + off, media_line, strlen(media_line));
    off += strlen(media_line);
    for (size_t i = 0; i < OV_SDP_MAX_ATTRIBUTES; i++) {
        memcpy(buf + off, attr_line, strlen(attr_line));
        off += strlen(attr_line);
    }
    buf[off] = 0;

    testrun(ov_sdp_validate(buf, off));
    s = ov_sdp_parse(buf, off);
    testrun(s);
    s = ov_sdp_session_free(s);

    memcpy(buf + off, attr_line, strlen(attr_line));
    off += strlen(attr_line);
    buf[off] = 0;
    testrun(!ov_sdp_validate(buf, off));
    testrun(NULL == ov_sdp_parse(buf, off));
    free(buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(check_create_masked_list);
    testrun_test(test_ov_sdp_parse);
    testrun_test(check_parsed_values);
    testrun_test(check_fuzz_findings);

    testrun_test(check_masked_connections);
    testrun_test(check_masked_lists);
    testrun_test(check_masked_time);
    testrun_test(check_masked_descriptions);
    testrun_test(check_parse_session_lines);
    testrun_test(check_media_and_attribute_caps);

    return testrun_counter;
}

testrun_run(all_tests);
