/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_http_body_test.c
        @author         Markus Töpfer

        @date           2020-12-10

        Unit tests for ov_http_body.c.

        ------------------------------------------------------------------------
*/
#include "ov_http_body.c"

#include <time.h>
#include <ov_test/testrun.h>

int test_ov_http_pointer_parse_transfer_encodings(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});

    char *string = "GET / HTTP/1.1\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));

    ov_memory_pointer array[10] = {0};
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(NULL, NULL, 0));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(msg, NULL, 0));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(NULL, array, 0));

    // no transfer encoding set, no size given for array
    testrun(OV_HTTP_PARSER_ABSENT ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));

    string = "GET / HTTP/1.1\r\nTransfer-Encoding:chunked\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));

    // transfer encoding set, no size given for array
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[0].start, array[0].length));
    for (size_t i = 0; i < 10; i++) {
        if (i > 0) {
            testrun(NULL == array[i].start);
            testrun(0 == array[i].length);
        }
    }

    // check whitespace
    string = "GET / HTTP/1.1\r\nTransfer-Encoding:  \t  chunked \t  \r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));

    // transfer encoding set, no size given for array
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[0].start, array[0].length));
    for (size_t i = 1; i < 10; i++) {
        testrun(NULL == array[i].start);
        testrun(0 == array[i].length);
    }

    // check whitespace multiple (chunked not last)
    string = "GET / HTTP/1.1\r\nTransfer-Encoding:  \t  chunked \t , gzip \t  "
             "\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    string = "GET / HTTP/1.1\r\nTransfer-Encoding:  \t  gzip \t,chunked \t  "
             "\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 2));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[1].start, array[1].length));
    testrun(0 == strncmp("gzip", (char *)array[0].start, array[0].length));
    for (size_t i = 2; i < 10; i++) {
        testrun(NULL == array[i].start);
        testrun(0 == array[i].length);
    }

    // check non whitespace multiple
    string = "GET / HTTP/1.1\r\nTransfer-Encoding:gzip,undef,chunked\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 2));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[2].start, array[2].length));
    testrun(0 == strncmp("gzip", (char *)array[0].start, array[0].length));
    testrun(0 == strncmp("undef", (char *)array[1].start, array[1].length));
    for (size_t i = 3; i < 10; i++) {
        testrun(NULL == array[i].start);
        testrun(0 == array[i].length);
    }

    // check multiple headers
    string = "GET / "
             "HTTP/"
             "1.1\r\nTransfer-Encoding:gzip\r\nTransfer-Encoding:"
             "undef\r\nTransfer-Encoding:chunked\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 2));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[2].start, array[2].length));
    testrun(0 == strncmp("gzip", (char *)array[0].start, array[0].length));
    testrun(0 == strncmp("undef", (char *)array[1].start, array[1].length));
    for (size_t i = 3; i < 10; i++) {
        testrun(NULL == array[i].start);
        testrun(0 == array[i].length);
    }

    string = "GET / "
             "HTTP/"
             "1.1\r\nTransfer-Encoding:chunked\r\nTransfer-Encoding:"
             "undef\r\nTransfer-Encoding:gzip\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    // multple chunked not last

    // check mix of headers and , separated whitespace multiple
    string = "GET / HTTP/1.1\r\nTransfer-Encoding: chunked , gzip  "
             "\r\nTransfer-Encoding: undef \r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    // check array cleanup (NOTE MUST be >= 3 to clean up previous set values)
    string = "GET / HTTP/1.1\r\nTransfer-Encoding:chunked\r\n\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));

    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[0].start, array[0].length));
    for (size_t i = 1; i < 10; i++) {
        testrun(NULL == array[i].start);
        testrun(0 == array[i].length);
    }

    // check mix of headers with , separated whitespace multiple and double
    // entries
    string = "GET / HTTP/1.1\r\n"
             "Transfer-Encoding: chunked , gzip  \r\n"
             "Transfer-Encoding: undef \r\n"
             "Transfer-Encoding: chunked , gzip  \r\n"
             "Transfer-Encoding: something; key=val  \r\n"
             "Transfer-Encoding: next; key = val , other; key = val  \r\n"
             "Transfer-Encoding: chunked\r\n"
             "\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    // chunked applied more than once is no valid message (RFC 7230 3.3.1),
    // the header is parsed anyway and the list of the encodings is available
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 0));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 2));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 4));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 5));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 6));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 7));
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 8));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 9));
    // check array
    testrun(0 == strncmp("chunked", (char *)array[0].start, array[0].length));
    testrun(0 == strncmp("gzip", (char *)array[1].start, array[1].length));
    testrun(0 == strncmp("undef", (char *)array[2].start, array[2].length));
    testrun(0 == strncmp("chunked", (char *)array[3].start, array[3].length));
    testrun(0 == strncmp("gzip", (char *)array[4].start, array[4].length));
    testrun(0 == strncmp("something; key=val", (char *)array[5].start,
                         array[5].length));
    testrun(0 == strncmp("next; key = val", (char *)array[6].start,
                         array[6].length));
    testrun(0 == strncmp("other; key = val", (char *)array[7].start,
                         array[7].length));
    testrun(0 == strncmp("chunked", (char *)array[8].start, array[8].length));
    for (size_t i = 9; i < 10; i++) {
        testrun(NULL == array[i].start);
        testrun(0 == array[i].length);
    }

    // check comma only
    string = "GET / HTTP/1.1\r\n"
             "Transfer-Encoding: ,\r\n"
             "\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    // check comma failures
    string = "GET / HTTP/1.1\r\n"
             "Transfer-Encoding: ,chunked\r\n"
             "\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    // check comma failures
    string = "GET / HTTP/1.1\r\n"
             "Transfer-Encoding: test,\r\n"
             "\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    // check comma failures
    string = "GET / HTTP/1.1\r\n"
             "Transfer-Encoding: test, ,chunked\r\n"
             "\r\n"
             "4\r\nbody\r\n0\r\n\r\n";

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    testrun(NULL == ov_http_message_free(msg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_validate_tranfer_encoding_grammar(void) {

    char *string = "chunked";

    ov_memory_pointer ptr = {0};

    testrun(!validate_tranfer_encoding_grammar(NULL, 0, NULL));
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string, 0, NULL));
    testrun(!validate_tranfer_encoding_grammar(NULL, strlen(string), NULL));

    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              &ptr));
    testrun(0 == strncmp(string, (char *)ptr.start, ptr.length));

    string = "compress";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));

    string = "deflate";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));

    string = "gzip";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));

    // non token
    string = "gz{ip";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));

    // unsupported whitespace
    string = " compress";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));
    string = "compress ";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));

    // extension
    string = "extension";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));

    // extension with parameter
    string = "extension;key=val";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));

    // extension with multiple parameter
    string = "extension;key=val;key=val;key=val;key=val";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              &ptr));
    testrun(0 == strncmp("extension", (char *)ptr.start, ptr.length));

    // extension with multiple parameter and supported whitespace
    string = "extension  ;  key = val  ;  key =  val     ; key  = val";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              &ptr));
    testrun(0 == strncmp("extension", (char *)ptr.start, ptr.length));

    // extension with wrong key value paring
    string = "extension;key=";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));
    string = "extension;key= ";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));
    string = "extension;=val";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));
    string = "extension;key=val;";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));
    string = "extension;";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));
    string = "extension;k=v;;";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));

    // extension with non token val
    string = "extension;key=val]ue";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));

    // extension with non token key
    string = "extension;ke[y=value";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), NULL));

    // extension with quoted string val
    string = "extension;key=\"va[]lue\"";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)string, strlen(string),
                                              NULL));

    // extension with multiple parameter and supported whitespace and non token
    string = "extension  ;  key=val  ;  key=v}al     ; key=val ;   key=val";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), &ptr));
    string = "extension  ;  k}ey=val  ;  key=val     ; key=val ;   key=val";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)string,
                                               strlen(string), &ptr));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_check_chunk_extension_grammar(void) {

    char *string = ";key=val";

    testrun(!check_chunk_extension_grammar(NULL, 0));
    testrun(!check_chunk_extension_grammar((uint8_t *)string, 0));
    testrun(!check_chunk_extension_grammar(NULL, strlen(string)));

    testrun(check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // no content
    string = ";";
    testrun(!check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content
    string = ";1=2;3=4;5=6";
    testrun(check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with empty last
    string = ";1=2;3=4;5=6;";
    testrun(!check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with empty middle
    string = ";1=2;3=4;;5=6";
    testrun(!check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with token failure in key
    string = ";1=2;ke]y=4;5=6";
    testrun(!check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with token failure in val
    string = ";1=2;key=va]l;5=6";
    testrun(!check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with quoted string val
    string = ";1=2;key=\"quoted[]string\";5=6";
    testrun(check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with non token non quoted string
    string = ";1=2;key=quoted[]string;5=6";
    testrun(!check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    // multi content with quoted string space
    string = ";1=2;key=\"quoted string\";5=6";
    testrun(check_chunk_extension_grammar((uint8_t *)string, strlen(string)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_chunked(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});

    char *string = "GET / HTTP/1.1\r\n\r\n";
    uint8_t *next = NULL;

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));

    testrun(msg->body.start == NULL);

    // no message body contained
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));

    // set body for testing
    //        012345678901234-5-6-7-89-0-12345-6-
    string = "GET / HTTP/1.1\r\n\r\n4\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->body.length == strlen("4\r\nbody\r\n0\r\n\r\n"));
    size_t len = msg->buffer->length;
    for (size_t i = 18; i < len - 1; i++) {
        msg->buffer->length = i;
        testrun(OV_HTTP_PARSER_PROGRESS == parse_chunked(msg, &next, NULL));
    }

    // parse with chunk-ext
    string = "GET / HTTP/1.1\r\n\r\n4;k=v\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->body.length == strlen("4;k=v\r\nbody\r\n0\r\n\r\n"));

    // parse with multiple chunk-ext
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1=1;2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->body.length == strlen("4;0=0;1=1;2=2\r\nbody\r\n0\r\n\r\n"));

    // parse with invalid chunk-ext (a name without value is valid)
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1]1;2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));

    // parse with invalid chunk-ext
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1=;2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));

    // parse with invalid chunk-ext
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1]=123;2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));

    // parse with invalid chunk-ext
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1=[];2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));

    // parse with multiple chunk-ext
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1=\"quoted\";2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->body.length == strlen("4;0=0;1=\"quoted\";2=2\r\nbody\r\n0\r\n\r\n"));

    // parse with inclomplet line
    string = "GET / HTTP/1.1\r\n\r\n4;0=0;1=\"quoted\";2=2\r\nbody\r\n0\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->body.start = msg->buffer->start + 18;

    for (size_t i = 0; i <= strlen(string); i++) {

        msg->buffer->length = i;

        if ((size_t)(msg->body.start - msg->buffer->start) >
            msg->buffer->length) {
            testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
        } else if (i < strlen(string)) {
            testrun(OV_HTTP_PARSER_PROGRESS == parse_chunked(msg, &next, NULL));
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
        }
    }
    // reparse chunked
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->body.length == strlen("4;0=0;1=\"quoted\";2=2\r\nbody\r\n0\r\n\r\n"));

    // parse END with multiple chunk-ext
    //        012345678901234-5-6-7-89012345678901-2-3-4-5
    string = "GET / HTTP/1.1\r\n\r\n0;0=0;1=1;2=2\r\n\r\nnext";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(msg->chunk.length == 0);
    testrun(msg->chunk.start[0] == '\r');
    testrun(msg->chunk.start == msg->buffer->start + 33);
    testrun(msg->body.length == strlen("0;0=0;1=1;2=2\r\n\r\n"));
    testrun(next[0] == 'n');
    testrun(next == msg->buffer->start + 35);

    // parse END without chunk-ext
    //        012345678901234-5-6-7-89-0-1-2-3456
    string = "GET / HTTP/1.1\r\n\r\n0\r\n\r\nnext";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    msg->body.start = msg->buffer->start + 18;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(msg->chunk.length == 0);
    testrun(msg->chunk.start[0] == '\r');
    testrun(msg->chunk.start == msg->buffer->start + 21);
    testrun(msg->body.length == strlen("0\r\n\r\n"));
    testrun(next[0] == 'n');
    testrun(next == msg->buffer->start + 23);

    testrun(NULL == ov_http_message_free(msg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_pointer_parse_message(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});

    //              012345678901234-5-6-7-
    char *string = "GET / HTTP/1.1\r\n\r\n";
    uint8_t *next = NULL;

    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(NULL, NULL));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));

    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(msg->body.length == 0);
    testrun(msg->chunk.start == NULL);
    testrun(msg->chunk.length == 0);
    testrun(msg->version.major == 1);
    testrun(msg->version.minor == 1);
    testrun(0 == strncasecmp("get", (char *)msg->request.method.start,
                             msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(msg->status.code == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(NULL == msg->header[0].name.start);
    testrun(NULL == msg->header[0].value.start);
    testrun(next == msg->buffer->start + 18);

    string = "GET / HTTP/1.1\r\n\r\nbody\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(msg->body.start == NULL);
    testrun(msg->body.length == 0);
    testrun(msg->chunk.start == NULL);
    testrun(msg->chunk.length == 0);
    testrun(msg->version.major == 1);
    testrun(msg->version.minor == 1);
    testrun(0 == strncasecmp("get", (char *)msg->request.method.start,
                             msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(msg->status.code == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(NULL == msg->header[0].name.start);
    testrun(NULL == msg->header[0].value.start);
    testrun(next == msg->buffer->start + 18);
    // this body is not a valid part of the message
    testrun(0 == strcmp((char *)next, "body\r\n"));

    // parse with content length set
    //        012345678901234-5-67890123456789012-3-4-5-67890-1-2
    string = "GET / HTTP/1.1\r\nContent-Length:4\r\n\r\nbody\r\nx";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(0 == strncmp("body", (char *)msg->body.start, msg->body.length));
    testrun(msg->body.start == msg->buffer->start + 36);
    testrun(msg->body.length == 4);
    testrun(msg->chunk.start == NULL);
    testrun(msg->chunk.length == 0);
    testrun(msg->version.major == 1);
    testrun(msg->version.minor == 1);
    testrun(0 == strncasecmp("get", (char *)msg->request.method.start,
                             msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(msg->status.code == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(0 == strncmp("Content-Length", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(NULL == msg->header[1].name.start);
    testrun(NULL == msg->header[1].value.start);
    testrun(next == msg->buffer->start + 40);
    // this body is not a valid part of the message
    testrun(0 == strcmp((char *)next, "\r\nx"));
    size_t len = msg->buffer->length;
    for (size_t i = 1; i < len; i++) {
        msg->buffer->length = i;
        if (i < 40) {
            testrun(OV_HTTP_PARSER_PROGRESS ==
                    ov_http_pointer_parse_message(msg, &next));
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS ==
                    ov_http_pointer_parse_message(msg, &next));
        }
    }

    // parse with transfer set
    // (the chunked body is ONE message up to the final CRLF of it)
    //        012345678901234-5-67890123456789012345678901-2-3-4-56-7-89012-3-4
    string = "GET / "
             "HTTP/1.1\r\nTransfer-Encoding:chunked\r\n\r\n4\r\nbody\r\n0\r\n\r\nx";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(0 == strncmp("4\r\nbody\r\n0\r\n\r\n", (char *)msg->body.start,
                         msg->body.length));
    testrun(msg->body.start == msg->buffer->start + 45);
    testrun(msg->body.length == 14);
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(msg->chunk.start == msg->buffer->start + 48);
    testrun(msg->chunk.length == 4);
    testrun(msg->version.major == 1);
    testrun(msg->version.minor == 1);
    testrun(0 == strncasecmp("get", (char *)msg->request.method.start,
                             msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(msg->status.code == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(0 == strncmp("Transfer-Encoding", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("chunked", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(NULL == msg->header[1].name.start);
    testrun(NULL == msg->header[1].value.start);
    testrun(next == msg->buffer->start + 59);
    // this body is not a valid part of the message
    testrun(0 == strcmp((char *)next, "x"));
    len = msg->buffer->length;
    for (size_t i = 1; i < len; i++) {
        msg->buffer->length = i;
        if (i < 59) {
            testrun(OV_HTTP_PARSER_PROGRESS ==
                    ov_http_pointer_parse_message(msg, &next));
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS ==
                    ov_http_pointer_parse_message(msg, &next));
        }
    }

    // parse with transfer and content length set
    //        012345678901234-5-67890123456789012345678901-2-34567890123456789-0-1-2-3
    string = "GET / "
             "HTTP/"
             "1.1\r\nTransfer-Encoding:chunked\r\nContent-Length:"
             "4\r\n\r\n4\r\nbody\r\nx";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));
    len = msg->buffer->length;
    for (size_t i = 1; i < len; i++) {
        msg->buffer->length = i;
        if (i < 63) {
            testrun(OV_HTTP_PARSER_PROGRESS ==
                    ov_http_pointer_parse_message(msg, &next));
        } else {
            testrun(OV_HTTP_PARSER_ERROR ==
                    ov_http_pointer_parse_message(msg, &next));
        }
    }

    // header order changed
    string = "GET / "
             "HTTP/"
             "1.1\r\nContent-Length:4\r\nTransfer-Encoding:"
             "chunked\r\n\r\n4\r\nbody\r\nx";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));
    len = msg->buffer->length;
    for (size_t i = 1; i < len; i++) {
        msg->buffer->length = i;
        if (i < 63) {
            testrun(OV_HTTP_PARSER_PROGRESS ==
                    ov_http_pointer_parse_message(msg, &next));
        } else {
            testrun(OV_HTTP_PARSER_ERROR ==
                    ov_http_pointer_parse_message(msg, &next));
        }
    }

    // parse with transfer and other headers set
    //        012345678901234-5-67890123456789012345678901-2-3456-7-8901-2-3-4-56-7-89012-3-4
    string = "GET / "
             "HTTP/"
             "1.1\r\nTransfer-Encoding:chunked\r\n1:1\r\n2:"
             "2\r\n\r\n4\r\nbody\r\n0\r\n\r\nx";
    testrun(ov_buffer_clear(msg->buffer));
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(0 == strncmp("4\r\nbody\r\n0\r\n\r\n", (char *)msg->body.start,
                         msg->body.length));
    testrun(msg->body.start == msg->buffer->start + 55);
    testrun(msg->body.length == 14);
    testrun(0 == strncmp("body", (char *)msg->chunk.start, msg->chunk.length));
    testrun(msg->chunk.start == msg->buffer->start + 58);
    testrun(msg->chunk.length == 4);
    testrun(msg->version.major == 1);
    testrun(msg->version.minor == 1);
    testrun(0 == strncasecmp("get", (char *)msg->request.method.start,
                             msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(msg->status.code == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(0 == strncmp("Transfer-Encoding", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("chunked", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(0 == strncmp("1", (char *)msg->header[1].value.start,
                         msg->header[1].value.length));
    testrun(0 == strncmp("2", (char *)msg->header[2].value.start,
                         msg->header[2].value.length));
    testrun(NULL == msg->header[3].name.start);
    testrun(NULL == msg->header[3].value.start);
    testrun(next == msg->buffer->start + 69);
    // next is not a valid part of the message
    testrun(0 == strcmp((char *)next, "x"));
    len = msg->buffer->length;
    for (size_t i = 1; i < len; i++) {
        msg->buffer->length = i;
        if (i < 69) {
            testrun(OV_HTTP_PARSER_PROGRESS ==
                    ov_http_pointer_parse_message(msg, &next));
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS ==
                    ov_http_pointer_parse_message(msg, &next));
        }
    }

    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state regression_parse(ov_http_message *msg,
                                             const char *string,
                                             uint8_t **next) {

    if (!ov_buffer_set(msg->buffer, string, strlen(string)))
        return OV_HTTP_PARSER_ERROR;

    return ov_http_pointer_parse_message(msg, next);
}

/*----------------------------------------------------------------------------*/

static uint8_t *regression_exact(const char *string, size_t *length) {

    /* A copy on the heap of the bytes of the string only, without the
     * terminating 0: a read behind it is seen by the address sanitizer. */

    *length = strlen(string);
    uint8_t *out = malloc(*length);
    if (out)
        memcpy(out, string, *length);
    return out;
}

/*----------------------------------------------------------------------------*/

int test_regression_chunked_last_chunk(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    uint8_t *next = NULL;

    /* The last chunk without the final CRLF is not complete: next was set
     * 2 bytes behind the content of the buffer with SUCCESS. */

    //                    012345678901234-5-67890123456789012345678901-2-3-4-
    const char *header = "GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    char string[200] = {0};

    snprintf(string, 200, "%s0\r\n", header);
    testrun(OV_HTTP_PARSER_PROGRESS == regression_parse(msg, string, &next));
    testrun(next <= msg->buffer->start + msg->buffer->length);

    snprintf(string, 200, "%s0\r\n\r", header);
    testrun(OV_HTTP_PARSER_PROGRESS == regression_parse(msg, string, &next));
    testrun(next <= msg->buffer->start + msg->buffer->length);

    snprintf(string, 200, "%s0\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_SUCCESS == regression_parse(msg, string, &next));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->body.start == msg->buffer->start + strlen(header));
    testrun(msg->body.length == 5);
    testrun(msg->chunk.length == 0);

    /* The 2 bytes behind the last chunk MUST be CRLF or a trailer, they
     * were skipped whatever they are. */

    snprintf(string, 200, "%s0\r\nXYGET /smuggled HTTP/1.1\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    snprintf(string, 200, "%s0\r\n\rX", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    /* trailer part */

    snprintf(string, 200, "%s0\r\nX-Trailer: 1\r\nY: 2\r\n\r\nnext", header);
    testrun(OV_HTTP_PARSER_SUCCESS == regression_parse(msg, string, &next));
    testrun(next == msg->buffer->start + msg->buffer->length -
                        strlen("next"));
    testrun(0 == memcmp(next, "next", strlen("next")));
    testrun(msg->body.length == strlen("0\r\nX-Trailer: 1\r\nY: 2\r\n\r\n"));

    size_t len = msg->buffer->length;
    for (size_t i = strlen(header); i < len - 4; i++) {
        msg->buffer->length = i;
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_message(msg, &next));
    }

    /* The same with the buffer handed over by IO */

    ov_http_message_config config =
        ov_http_message_config_init((ov_http_message_config){0});

    snprintf(string, 200, "%s0\r\n", header);

    ov_buffer *buffer = ov_buffer_create(strlen(string));
    testrun(buffer);
    testrun(ov_buffer_set(buffer, string, strlen(string)));

    ov_buffer *input = buffer;
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    ov_http_message *out = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(input == buffer);
    testrun(0 == strncmp(string, (char *)buffer->start, buffer->length));
    out = ov_http_message_free(out);

    testrun(ov_buffer_push(buffer, "\r\n", 2));
    out = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(out);
    testrun(NULL == input);
    testrun(out->buffer == buffer);
    testrun(NULL == ov_http_message_free(out));

    testrun(NULL == ov_http_message_free(msg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_chunked_all_chunks(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    uint8_t *next = NULL;

    /* All chunks of a chunked body belong to ONE message. The message ended
     * with the first chunk, so the chunks behind it were parsed as the next
     * message and refused. */

    //                    012345678901234-5-67890123456789012345678901-2-3-4-
    const char *header = "GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    const char *body = "5\r\nhello\r\n3;k=v\r\nabc\r\n1\r\n!\r\n0\r\n\r\n";
    char string[300] = {0};

    snprintf(string, 300, "%s%sGET /next HTTP/1.1\r\n\r\n", header, body);

    testrun(OV_HTTP_PARSER_SUCCESS == regression_parse(msg, string, &next));
    testrun(msg->body.start == msg->buffer->start + strlen(header));
    testrun(msg->body.length == strlen(body));
    testrun(0 == memcmp(body, msg->body.start, msg->body.length));
    testrun(msg->chunk.start == msg->body.start + 3);
    testrun(msg->chunk.length == 5);
    testrun(0 == memcmp("hello", msg->chunk.start, 5));
    testrun(next == msg->body.start + msg->body.length);
    testrun(next == msg->buffer->start + msg->buffer->length -
                        strlen("GET /next HTTP/1.1\r\n\r\n"));
    testrun(0 == memcmp(next, "GET /next HTTP/1.1\r\n\r\n", strlen("GET /next HTTP/1.1\r\n\r\n")));

    size_t all = strlen(header) + strlen(body);

    for (size_t i = strlen(header); i < all; i++) {
        msg->buffer->length = i;
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_message(msg, &next));
    }

    msg->buffer->length = all;
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(next == msg->buffer->start + all);

    /* chunk data without CRLF behind it */

    snprintf(string, 300, "%s5\r\nhelloXX0\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    /* second chunk invalid */

    snprintf(string, 300, "%s5\r\nhello\r\nxyz\r\nabc\r\n0\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    /* no chunk size */

    snprintf(string, 300, "%s\r\nhello\r\n0\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    /* chunk size which is no int64_t */

    snprintf(string, 300, "%sFFFFFFFFFFFFFFFE\r\nhello\r\n0\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    /* a huge chunk is refused with its size line (default body limit),
     * it is not waited for */

    snprintf(string, 300, "%s7FFFFFFFFFFFFFFF\r\nhello\r\n0\r\n\r\n", header);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));
    testrun(next <= msg->buffer->start + msg->buffer->length);

    testrun(NULL == ov_http_message_free(msg));

    /* The message handed out by pop is the whole chunked message, followed
     * by the next one */

    ov_http_message_config config =
        ov_http_message_config_init((ov_http_message_config){0});

    snprintf(string, 300, "%s%sGET /next HTTP/1.1\r\n\r\n", header, body);

    ov_buffer *input = ov_buffer_create(strlen(string));
    testrun(input);
    testrun(ov_buffer_set(input, string, strlen(string)));

    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    ov_http_message *out = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(out);
    testrun(out->buffer->length == all);
    testrun(out->body.length == strlen(body));
    testrun(input);
    testrun(input->length == strlen("GET /next HTTP/1.1\r\n\r\n"));
    testrun(NULL == ov_http_message_free(out));

    out = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(out);
    testrun(NULL == input);
    testrun(0 == strncmp("/next", (char *)out->request.uri.start,
                         out->request.uri.length));
    testrun(NULL == ov_http_message_free(out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_chunk_max_bytes(void) {

    /* config.chunk.max_bytes was set by the config, but never used */

    ov_http_message *msg = ov_http_message_create(
        (ov_http_message_config){.chunk.max_bytes = 4});
    testrun(msg);
    testrun(4 == msg->config.chunk.max_bytes);

    uint8_t *next = NULL;

    testrun(OV_HTTP_PARSER_SUCCESS ==
            regression_parse(msg,
                             "GET / HTTP/1.1\r\nTransfer-Encoding:chunked\r\n"
                             "\r\n4\r\nbody\r\n4\r\nbody\r\n0\r\n\r\n",
                             &next));

    testrun(OV_HTTP_PARSER_ERROR ==
            regression_parse(msg,
                             "GET / HTTP/1.1\r\nTransfer-Encoding:chunked\r\n"
                             "\r\n5\r\nhello\r\n0\r\n\r\n",
                             &next));

    // refused with the size line, the data is not waited for
    testrun(OV_HTTP_PARSER_ERROR ==
            regression_parse(msg,
                             "GET / HTTP/1.1\r\nTransfer-Encoding:chunked\r\n"
                             "\r\n4\r\nbody\r\nFFFF\r\n",
                             &next));

    testrun(NULL == ov_http_message_free(msg));

    // unlimited without config
    msg = ov_http_message_create((ov_http_message_config){0});
    testrun(OV_HTTP_PARSER_SUCCESS ==
            regression_parse(msg,
                             "GET / HTTP/1.1\r\nTransfer-Encoding:chunked\r\n"
                             "\r\n5\r\nhello\r\n0\r\n\r\n",
                             &next));
    testrun(NULL == ov_http_message_free(msg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_content_length(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    uint8_t *next = NULL;
    char string[300] = {0};

    /* Digits only. "-5" was a body of nearly SIZE_MAX bytes with next in
     * front of the body, an empty value took the digits of the body. */

    const char *invalid[] = {"-5",
                             "+5",
                             "",
                             " ",
                             "5a",
                             "a5",
                             "0x5",
                             "5 5",
                             "5,5",
                             "5.0",
                             "99999999999999999999999999999999999999",
                             "18446744073709551616"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(string, 300,
                 "POST / HTTP/1.1\r\nContent-Length:%s\r\n\r\n5\r\nbody",
                 invalid[i]);

        testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));
        testrun(next == msg->buffer->start);
    }

    /* optional whitespace around the value */

    const char *valid[] = {"4", " 4", "4 ", " \t 4 \t ", "0004"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        snprintf(string, 300,
                 "POST / HTTP/1.1\r\nContent-Length:%s\r\n\r\nbodynext",
                 valid[i]);

        testrun(OV_HTTP_PARSER_SUCCESS ==
                regression_parse(msg, string, &next));
        testrun(msg->body.length == 4);
        testrun(0 == memcmp("body", msg->body.start, 4));
        testrun(next == msg->body.start + 4);
        testrun(next == msg->buffer->start + msg->buffer->length -
                            strlen("next"));
        testrun(0 == memcmp(next, "next", strlen("next")));
    }

    /* a length the buffer does not contain yet */

    testrun(OV_HTTP_PARSER_PROGRESS ==
            regression_parse(
                msg,
                "POST / HTTP/1.1\r\nContent-Length:1000\r\n\r\n"
                "body",
                &next));
    testrun(next <= msg->buffer->start + msg->buffer->length);

    /* a length above the body limit is not waited for */

    testrun(OV_HTTP_PARSER_ERROR ==
            regression_parse(
                msg,
                "POST / HTTP/1.1\r\nContent-Length:18446744073709551615\r\n\r\n"
                "body",
                &next));
    testrun(next <= msg->buffer->start + msg->buffer->length);

    testrun(OV_HTTP_PARSER_SUCCESS ==
            regression_parse(msg, "POST / HTTP/1.1\r\nContent-Length:0\r\n\r\n",
                             &next));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(0 == msg->body.length);

    testrun(NULL == ov_http_message_free(msg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_transfer_encoding(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    uint8_t *next = NULL;
    char string[300] = {0};

    /* RFC 9112 Section 6.3: only "chunked" is supported; reject unsupported
     * transfer codings including prefixes like "gzip, chunked". */

    const char *invalid[] = {"gzip",         "c",
                             "chunke",       "chunkedx",
                             "gzip, c",      "gzip, chunke",
                             "xchunked",     "chunked, gzip",
                             "chunked,",     ",chunked",
                             "chunked, chunked", "identity",
                             "gzip, chunked", "gzip,chunked",
                             "gzip , ChUnKeD", "a;b=c, chunked"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(string, 300,
                 "GET / HTTP/1.1\r\nTransfer-Encoding: %s\r\n\r\n"
                 "3\r\nabc\r\n0\r\n\r\n",
                 invalid[i]);

        testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));
    }

    const char *valid[] = {"chunked", "CHUNKED", "Chunked", " chunked "};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        snprintf(string, 300,
                 "GET / HTTP/1.1\r\nTransfer-Encoding: %s\r\n\r\n"
                 "3\r\nabc\r\n0\r\n\r\n",
                 valid[i]);

        testrun(OV_HTTP_PARSER_SUCCESS ==
                regression_parse(msg, string, &next));
        testrun(next == msg->buffer->start + msg->buffer->length);
        testrun(msg->chunk.length == 3);
    }

    /* ov_http_pointer_parse_transfer_encodings still parses multi-item header
     * lists cleanly (tested via header parsing directly). */

    ov_memory_pointer array[5] = {0};
    const char *te_hdr = "Transfer-Encoding: gzip \t,  x ; k = v ,chunked \r\n\r\n";
    testrun(ov_http_message_clear(msg));
    testrun(ov_buffer_set(msg->buffer, te_hdr, strlen(te_hdr)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header(msg->buffer->start, msg->buffer->length,
                                         msg->header, msg->config.header.capacity,
                                         msg->config.header.max_bytes_line,
                                         &next));

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 5));

    testrun(array[0].length == 4);
    testrun(0 == memcmp("gzip", array[0].start, 4));
    testrun(array[1].length == strlen("x ; k = v"));
    testrun(0 == memcmp("x ; k = v", array[1].start, array[1].length));
    testrun(array[2].length == 7);
    testrun(0 == memcmp("chunked", array[2].start, 7));
    testrun(NULL == array[3].start);

    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 2));

    /* name and parameters of the grammar check */

    ov_memory_pointer name = {0};

    const char *item = "gzip;a=b";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)item, strlen(item),
                                              &name));
    testrun(name.length == 4);
    testrun(0 == memcmp("gzip", name.start, 4));

    item = "gzip ; key=val ; k=\"quoted\"";
    testrun(validate_tranfer_encoding_grammar((uint8_t *)item, strlen(item),
                                              &name));
    testrun(name.length == 4);

    item = "gzip;=b";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)item, strlen(item),
                                               &name));

    item = "gzip;a=";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)item, strlen(item),
                                               &name));

    item = "gzip;k]=v";
    testrun(!validate_tranfer_encoding_grammar((uint8_t *)item, strlen(item),
                                               &name));

    /* nothing is read behind the length given */

    size_t len = 0;
    uint8_t *exact = regression_exact("gzip; a = ", &len);
    testrun(exact);
    testrun(!validate_tranfer_encoding_grammar(exact, len, &name));
    free(exact);

    exact = regression_exact("gzip; ", &len);
    testrun(exact);
    testrun(!validate_tranfer_encoding_grammar(exact, len, &name));
    free(exact);

    exact = regression_exact(";a=b", &len);
    testrun(exact);
    testrun(check_chunk_extension_grammar(exact, len));
    testrun(!check_chunk_extension_grammar(exact, 1));
    testrun(!check_chunk_extension_grammar(exact, 3));
    free(exact);

    testrun(NULL == ov_http_message_free(msg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_pop(void) {

    ov_http_message_config config =
        ov_http_message_config_init((ov_http_message_config){0});

    ov_http_parser_state state = OV_HTTP_PARSER_SUCCESS;
    ov_buffer *input = NULL;

    testrun(NULL == ov_http_message_pop(NULL, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    state = OV_HTTP_PARSER_SUCCESS;
    testrun(NULL == ov_http_message_pop(&input, NULL, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    testrun(NULL == ov_http_message_pop(&input, &config, NULL));

    // no buffer
    state = OV_HTTP_PARSER_SUCCESS;
    testrun(NULL == ov_http_message_pop(&input, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    // empty buffer
    input = ov_buffer_create(100);
    testrun(input);
    ov_buffer *buffer = input;

    ov_http_message *msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(input == buffer);
    msg = ov_http_message_free(msg);

    /* Two messages and some garbage: the state of the second message was
     * seen for the garbage too, as *state was not set on error. */

    const char *string = "GET /1 HTTP/1.1\r\nHost: a\r\n\r\n"
                         "POST /2 HTTP/1.1\r\nContent-Length: 4\r\n\r\nbody"
                         "\x01garbage\r\n\r\n";

    testrun(ov_buffer_set(input, string, strlen(string)));

    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(msg->buffer == buffer);
    testrun(msg->buffer->length == strlen("GET /1 HTTP/1.1\r\nHost: a\r\n\r\n"));
    testrun(input);
    testrun(input != buffer);
    testrun(0 == strncmp("/1", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(NULL == ov_http_message_free(msg));

    buffer = input;

    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(msg->buffer == buffer);
    testrun(4 == msg->body.length);
    testrun(0 == memcmp("body", msg->body.start, 4));
    testrun(input);
    testrun(input != buffer);
    testrun(input->length == strlen("\x01garbage\r\n\r\n"));
    testrun(NULL == ov_http_message_free(msg));

    buffer = input;

    testrun(OV_HTTP_PARSER_SUCCESS == state);
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(NULL == msg);
    testrun(OV_HTTP_PARSER_ERROR == state);

    // the buffer is unchanged and still the buffer of the caller
    testrun(input == buffer);
    testrun(ov_buffer_cast(input));
    testrun(input->length == strlen("\x01garbage\r\n\r\n"));
    testrun(0 == memcmp("\x01garbage\r\n\r\n", input->start, input->length));

    /* A message which is not complete */

    string = "POST /2 HTTP/1.1\r\nContent-Length: 4\r\n\r\nbod";
    testrun(ov_buffer_set(input, string, strlen(string)));

    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(input == buffer);
    testrun(input->length == strlen(string));
    if (msg) {
        testrun(NULL == msg->buffer);
        msg = ov_http_message_free(msg);
    }

    /* A config which is not initialized (no header capacity) */

    string = "GET /1 HTTP/1.1\r\nHost: a\r\n\r\n";
    testrun(ov_buffer_set(input, string, strlen(string)));

    ov_http_message_config empty = {0};

    msg = ov_http_message_pop(&input, &empty, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(NULL == input);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(ov_http_header_get(msg->header, msg->config.header.capacity,
                               "host"));
    testrun(NULL == ov_http_message_free(msg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_buffer *limit_chunked_body(const char *head, size_t chunks,
                                     size_t chunk_size) {

    /* head, chunks of chunk_size 'x' each, last chunk and final CRLF */

    char line[32] = {0};
    int len = snprintf(line, sizeof(line), "%zx\r\n", chunk_size);

    size_t size = strlen(head) + chunks * ((size_t)len + chunk_size + 2) + 6;

    ov_buffer *buffer = ov_buffer_create(size);
    if (!buffer)
        return NULL;

    ov_buffer_push(buffer, (void *)head, strlen(head));

    uint8_t *data = calloc(1, chunk_size + 2);
    memset(data, 'x', chunk_size);
    memcpy(data + chunk_size, "\r\n", 2);

    for (size_t i = 0; i < chunks; i++) {
        ov_buffer_push(buffer, line, (size_t)len);
        ov_buffer_push(buffer, data, chunk_size + 2);
    }

    free(data);
    ov_buffer_push(buffer, "0\r\n\r\n", 5);
    return buffer;
}

/*----------------------------------------------------------------------------*/

int test_regression_body_limit_content_length(void) {

    /* There was no limit of a body: any Content-Length a size_t holds was
     * waited for (in PROGRESS). It is refused with the header now. */

    ov_http_message *msg =
        ov_http_message_create((ov_http_message_config){0});
    testrun(msg);
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES == msg->config.body.max_bytes);

    char string[300] = {0};
    uint8_t *next = NULL;

    // at the limit it is waited for
    snprintf(string, sizeof(string),
             "POST / HTTP/1.1\r\nContent-Length: %d\r\n\r\nbody",
             OV_HTTP_DEFAULT_MAX_BODY_BYTES);
    testrun(OV_HTTP_PARSER_PROGRESS == regression_parse(msg, string, &next));

    // above it is refused at once
    snprintf(string, sizeof(string),
             "POST / HTTP/1.1\r\nContent-Length: %d\r\n\r\n",
             OV_HTTP_DEFAULT_MAX_BODY_BYTES + 1);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));
    testrun(next == msg->buffer->start);

    snprintf(string, sizeof(string),
             "POST / HTTP/1.1\r\nContent-Length: %zu\r\n\r\n", SIZE_MAX);
    testrun(OV_HTTP_PARSER_ERROR == regression_parse(msg, string, &next));

    testrun(NULL == ov_http_message_free(msg));

    // a configured smaller limit
    msg = ov_http_message_create(
        (ov_http_message_config){.body.max_bytes = 4});
    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS ==
            regression_parse(msg,
                             "POST / HTTP/1.1\r\nContent-Length: 4\r\n\r\nbody",
                             &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            regression_parse(msg,
                             "POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\n",
                             &next));
    testrun(NULL == ov_http_message_free(msg));

    // a configured larger limit is honoured, by pop too
    ov_http_message_config config = {
        .body.max_bytes = 4 * OV_HTTP_DEFAULT_MAX_BODY_BYTES};

    size_t length = OV_HTTP_DEFAULT_MAX_BODY_BYTES + 1;
    snprintf(string, sizeof(string),
             "POST / HTTP/1.1\r\nContent-Length: %zu\r\n\r\n", length);

    ov_buffer *input = ov_buffer_create(strlen(string) + length);
    testrun(ov_buffer_set(input, string, strlen(string)));

    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    msg = ov_http_message_free(msg);

    // with the default config pop refuses it
    ov_http_message_config dflt = {0};
    testrun(NULL == ov_http_message_pop(&input, &dflt, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    memset(input->start + input->length, 'b', length);
    input->length += length;

    ov_buffer *buffer = input;
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(msg->buffer == buffer);
    testrun(NULL == input);
    testrun(length == msg->body.length);
    testrun(NULL == ov_http_message_free(msg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_body_limit_chunked(void) {

    /* A chunked body grew without limit with each chunk. */

    const char *head = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";

    ov_http_message_config config = {.body.max_bytes = 100};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    // 9 chunks of 1 byte: 9 * 6 + 5 = 59 bytes
    ov_buffer *input = limit_chunked_body(head, 9, 1);
    ov_http_message *msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(59 == msg->body.length);
    testrun(NULL == ov_http_message_free(msg));
    testrun(NULL == input);

    // 19 chunks of 1 byte: 19 * 6 + 5 = 119 bytes
    input = limit_chunked_body(head, 19, 1);
    testrun(NULL == ov_http_message_pop(&input, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    input = ov_buffer_free(input);

    // refused with the size line: 50 bytes received, chunk of 0x40
    input = ov_buffer_create(1000);
    testrun(ov_buffer_set(input, head, strlen(head)));
    testrun(ov_buffer_push(input, "2c\r\n", 4));
    for (size_t i = 0; i < 0x2c; i++)
        testrun(ov_buffer_push(input, "x", 1));
    testrun(ov_buffer_push(input, "\r\n", 2));
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    msg = ov_http_message_free(msg);
    testrun(ov_buffer_push(input, "40\r\n", 4));
    testrun(NULL == ov_http_message_pop(&input, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    input = ov_buffer_free(input);

    // a body of exactly the limit is fine: 4 + 0x59 + 2 + 5 == 100
    input = limit_chunked_body(head, 1, 0x59);
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(100 == msg->body.length);
    testrun(NULL == ov_http_message_free(msg));

    // one byte more is not
    input = limit_chunked_body(head, 1, 0x5a);
    testrun(NULL == ov_http_message_pop(&input, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    input = ov_buffer_free(input);

    // an endless trailer part is refused beyond the limit too
    input = ov_buffer_create(1000);
    testrun(ov_buffer_set(input, head, strlen(head)));
    testrun(ov_buffer_push(input, "0\r\n", 3));
    // 3 + 8 * 12 == 99
    for (size_t i = 0; i < 8; i++)
        testrun(ov_buffer_push(input, "a: 1234567\r\n", 12));
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    msg = ov_http_message_free(msg);
    testrun(ov_buffer_push(input, "a: 1234567\r\n", 12));
    testrun(NULL == ov_http_message_pop(&input, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    input = ov_buffer_free(input);

    // received bytes beyond the limit within a chunk size line
    input = ov_buffer_create(1000);
    testrun(ov_buffer_set(input, head, strlen(head)));
    for (size_t i = 0; i < 16; i++)
        testrun(ov_buffer_push(input, "1\r\nx\r\n", 6));
    testrun(ov_buffer_push(input, "1;a=b", 5));
    testrun(NULL == ov_http_message_pop(&input, &config, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    input = ov_buffer_free(input);

    // the default: 300 chunks of 4096 bytes are above 1 MB
    ov_http_message_config dflt = {0};
    input = limit_chunked_body(head, 300, 4096);
    testrun(NULL == ov_http_message_pop(&input, &dflt, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    // a configured larger limit is honoured
    config = (ov_http_message_config){
        .body.max_bytes = 2 * OV_HTTP_DEFAULT_MAX_BODY_BYTES};
    ov_buffer *buffer = input;
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg->buffer == buffer);
    testrun(300 * (6 + 4096 + 2) + 5 == msg->body.length);
    testrun(NULL == ov_http_message_free(msg));

    // so is a larger chunk limit (with a body limit above it)
    config = (ov_http_message_config){
        .body.max_bytes = 3 * OV_HTTP_DEFAULT_MAX_BODY_BYTES,
        .chunk.max_bytes = 2 * OV_HTTP_DEFAULT_MAX_BODY_BYTES};
    input = limit_chunked_body(head, 1, OV_HTTP_DEFAULT_MAX_BODY_BYTES + 1);
    testrun(NULL == ov_http_message_pop(&input, &dflt, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    msg = ov_http_message_pop(&input, &config, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES + 1 == msg->chunk.length);
    testrun(NULL == ov_http_message_free(msg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_pop_at(void) {

    ov_http_message_config config = {0};
    ov_http_parser_progress progress = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_SUCCESS;
    size_t offset = 0;

    testrun(NULL == ov_http_message_pop_at(NULL, &offset, &config, &progress,
                                           &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    const char *request = "GET /a HTTP/1.1\r\nHost: x\r\n\r\n";
    size_t len = strlen(request);

    // many pipelined requests within one input, and the start of one more
    size_t count = 5000;
    ov_buffer *input = ov_buffer_create(count * len + 10);
    testrun(input);
    for (size_t i = 0; i < count; i++)
        testrun(ov_buffer_push(input, (uint8_t *)request, len));
    testrun(ov_buffer_push(input, (uint8_t *)"GET /b HTT", 10));

    testrun(NULL == ov_http_message_pop_at(input, NULL, &config, &progress,
                                           &state));
    testrun(NULL == ov_http_message_pop_at(input, &offset, NULL, &progress,
                                           &state));
    testrun(NULL == ov_http_message_pop_at(input, &offset, &config, &progress,
                                           NULL));

    clock_t start = clock();

    for (size_t i = 0; i < count; i++) {

        ov_http_message *msg = ov_http_message_pop_at(input, &offset, &config,
                                                      &progress, &state);
        testrun(OV_HTTP_PARSER_SUCCESS == state);
        testrun(msg);
        // a buffer of its own, the input is unchanged
        testrun(msg->buffer != input);
        testrun(len == msg->buffer->length);
        testrun(0 == memcmp(msg->request.uri.start, "/a", 2));
        testrun((i + 1) * len == offset);
        msg = ov_http_message_free(msg);
    }

    // linear (quadratic were 5000 copies of up to 150 KB)
    testrun((clock() - start) < 2 * CLOCKS_PER_SEC);
    testrun(count * len + 10 == input->length);

    ov_http_message *msg =
        ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(count * len == offset);
    msg = ov_http_message_free(msg);

    offset = input->length;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_PROGRESS == state);

    // not HTTP behind the offset
    testrun(ov_buffer_set(input, (uint8_t *)"\x01\x02\x03 x\r\n\r\n", 8));
    offset = 0;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(0 == offset);

    /* A chunked body at offset 0 goes on with its progress, as with
     * ov_http_message_pop_resume */

    const char *head = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    testrun(ov_buffer_set(input, (uint8_t *)head, strlen(head)));
    testrun(ov_buffer_push(input, (uint8_t *)"1\r\nx\r\n", 6));

    offset = 0;
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(progress.buffer == input);
    msg = ov_http_message_free(msg);

    testrun(ov_buffer_push(input, (uint8_t *)"0\r\n\r\n", 5));
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(input->length == offset);
    testrun(1 == msg->chunk.length);
    testrun('x' == msg->chunk.start[0]);
    testrun(NULL == progress.buffer);
    msg = ov_http_message_free(msg);

    testrun(NULL == ov_buffer_free(input));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_chunked_resume(void) {

    /* Each pop parsed a chunked body from its start, quadratic for many
     * small chunks in many reads. ov_http_message_pop_resume goes on where
     * it stopped. */

    const char *head = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";

    // 150000 chunks of 1 byte, 900 KB: below the default limit of 1 MB
    size_t chunks = 150000;
    ov_buffer *all = limit_chunked_body(head, chunks, 1);
    testrun(all);
    size_t body_length = chunks * 6 + 5;
    testrun(strlen(head) + body_length == all->length);

    ov_http_message_config config = {0};
    ov_http_parser_progress progress = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    ov_buffer *input = ov_buffer_create(all->length);
    ov_buffer *buffer = input;
    ov_http_message *msg = NULL;

    // received in pieces of 1000 bytes
    size_t pos = 0;
    size_t calls = 0;

    while (pos < all->length) {

        size_t len = all->length - pos;
        if (len > 1000)
            len = 1000;

        testrun(ov_buffer_push(input, all->start + pos, len));
        pos += len;
        calls++;

        msg = ov_http_message_pop_resume(&input, &config, &progress, &state);

        if (pos < all->length) {
            testrun(OV_HTTP_PARSER_PROGRESS == state);
            testrun(input == buffer);
            msg = ov_http_message_free(msg);
            // only the chunks behind the ones parsed are parsed next time
            testrun(progress.buffer == buffer);
            testrun(progress.offset + 6 > pos - strlen(head));
        }
    }

    testrun(calls > 900);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(msg->buffer == buffer);
    testrun(NULL == input);
    testrun(body_length == msg->body.length);
    testrun(1 == msg->chunk.length);
    testrun('x' == msg->chunk.start[0]);
    // reset on success
    testrun(NULL == progress.buffer);
    testrun(0 == progress.offset);
    testrun(NULL == ov_http_message_free(msg));

    /* byte by byte with chunk extensions and a trailer: the same result as
     * parsed at once, for any position the input is split */

    const char *string =
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5;a=b\r\nhello\r\n1\r\n \r\n5\r\nworld\r\n0;x=y\r\n"
        "Trailer: some\r\nOther: field\r\n\r\n"
        "GET /next HTTP/1.1\r\n\r\n";

    size_t message_length =
        strlen(string) - strlen("GET /next HTTP/1.1\r\n\r\n");
    size_t length = strlen(string);

    input = ov_buffer_create(length);
    buffer = input;
    progress = (ov_http_parser_progress){0};

    for (size_t i = 0; i < message_length; i++) {

        testrun(ov_buffer_push(input, (void *)(string + i), 1));
        msg = ov_http_message_pop_resume(&input, &config, &progress, &state);

        if (i + 1 < message_length) {
            testrun(OV_HTTP_PARSER_PROGRESS == state);
            msg = ov_http_message_free(msg);
        }
    }

    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg->buffer == buffer);
    testrun(NULL == input);
    testrun(5 == msg->chunk.length);
    testrun(0 == memcmp("hello", msg->chunk.start, 5));
    testrun(message_length - strlen(head) == msg->body.length);
    testrun(NULL == ov_http_message_free(msg));

    // the rest at once: the message and the next one behind it
    input = ov_buffer_create(length);
    testrun(ov_buffer_set(input, string, length));
    buffer = input;
    msg = ov_http_message_pop_resume(&input, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg->buffer == buffer);
    testrun(message_length == msg->buffer->length);
    testrun(input);
    testrun(0 == memcmp("GET /next", input->start, 9));
    testrun(NULL == ov_http_message_free(msg));

    /* A progress of some other buffer is not used */

    ov_buffer *other = ov_buffer_create(length);
    testrun(ov_buffer_set(other, string, 64));
    msg = ov_http_message_pop_resume(&other, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    msg = ov_http_message_free(msg);
    testrun(progress.buffer == other);
    testrun(progress.offset > 0);

    testrun(ov_buffer_set(input, "GET / HTTP/1.1\r\nTransfer-Encoding: chunked"
                                 "\r\n\r\n3\r\nabc\r\n0\r\n\r\n",
                          strlen("GET / HTTP/1.1\r\nTransfer-Encoding: chunked"
                                 "\r\n\r\n3\r\nabc\r\n0\r\n\r\n")));
    msg = ov_http_message_pop_resume(&input, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(3 == msg->chunk.length);
    testrun(0 == memcmp("abc", msg->chunk.start, 3));
    testrun(NULL == ov_http_message_free(msg));

    // an error resets the progress
    progress = (ov_http_parser_progress){0};
    msg = ov_http_message_pop_resume(&other, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    msg = ov_http_message_free(msg);
    testrun(progress.buffer == other);
    testrun(ov_buffer_push(other, "xxx", 3));
    testrun(NULL ==
            ov_http_message_pop_resume(&other, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(NULL == progress.buffer);

    other = ov_buffer_free(other);
    all = ov_buffer_free(all);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int pop_at_bytewise(const char *text, size_t length, size_t max_line,
                           size_t *parses, ov_http_parser_state *last) {

    /* The message arrives byte by byte: PROGRESS until it is complete, and
     * parsed with a completed line (or body) only */

    ov_http_message_config config = {.header.max_bytes_line = max_line};
    config = ov_http_message_config_init(config);
    ov_http_parser_progress progress = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
    size_t offset = 0;

    ov_buffer *input = ov_buffer_create(length + 1);
    testrun(input);

    *parses = 0;

    for (size_t i = 0; i < length; i++) {

        testrun(ov_buffer_push(input, (uint8_t *)text + i, 1));

        ov_http_message *msg = ov_http_message_pop_at(input, &offset, &config,
                                                      &progress, &state);
        *last = state;

        // (a message is returned whenever it was parsed)
        if (msg)
            (*parses)++;

        if (OV_HTTP_PARSER_SUCCESS == state) {
            testrun(msg);
            testrun(i + 1 == length);
            testrun(offset == length);
        } else if (OV_HTTP_PARSER_PROGRESS == state) {
            testrun(i + 1 < length);
        }

        msg = ov_http_message_free(msg);

        if (OV_HTTP_PARSER_ERROR == state)
            break;
    }

    input = ov_buffer_free(input);
    return 0;
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_pop_at_bytewise(void) {

    size_t parses = 0;
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    // head only: parsed once for the first byte, then for each line end
    const char *get = "GET /a HTTP/1.1\r\nHost: x\r\nAccept: */*\r\n\r\n";
    testrun(0 == pop_at_bytewise(get, strlen(get), 0, &parses, &state));
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(parses <= 1 + 4);

    // with a body: not parsed while it arrives
    char post[1200] = {0};
    int head = snprintf(post, sizeof(post),
                        "POST /a HTTP/1.1\r\nHost: x\r\n"
                        "Content-Length: 1000\r\n\r\n");
    memset(post + head, 'x', 1000);
    testrun(0 == pop_at_bytewise(post, head + 1000, 0, &parses, &state));
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(parses <= 1 + 4 + 1);

    // line ends within the body are none of the head
    memset(post + head, '\n', 1000);
    testrun(0 == pop_at_bytewise(post, head + 1000, 0, &parses, &state));
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(parses <= 1 + 4 + 1);

    // chunked
    const char *chunked = "POST /a HTTP/1.1\r\nHost: x\r\n"
                          "Transfer-Encoding: chunked\r\n\r\n"
                          "5\r\nabcde\r\n3\r\nxyz\r\n0\r\n\r\n";
    testrun(0 == pop_at_bytewise(chunked, strlen(chunked), 0, &parses, &state));
    testrun(OV_HTTP_PARSER_SUCCESS == state);

    // a line which never ends is an error still, once it is too long
    char longline[400] = {0};
    head = snprintf(longline, sizeof(longline), "GET /a HTTP/1.1\r\nHost: ");
    memset(longline + head, 'x', sizeof(longline) - head);
    testrun(0 == pop_at_bytewise(longline, sizeof(longline), 100, &parses,
                                 &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    // so is a line which is none
    const char *bad = "GET /a HTTP/1.1\r\nno header\r\n\r\n";
    testrun(0 == pop_at_bytewise(bad, strlen(bad), 0, &parses, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define B(s) ((const uint8_t *)(s)), (sizeof(s) - 1)

static ov_http_message *message_with(const char *content,
                                     ov_http_message_config config) {

    ov_http_message *msg = ov_http_message_create(config);
    if (!msg)
        return NULL;
    if (!ov_buffer_set(msg->buffer, content, strlen(content)))
        return ov_http_message_free(msg);
    return msg;
}

/*----------------------------------------------------------------------------*/

int check_transfer_grammar_details(void) {

    ov_memory_pointer name = {0};

    // no name in front of the parameter
    testrun(!validate_tranfer_encoding_grammar(B(";a=b"), &name));
    // name which is no token
    testrun(!validate_tranfer_encoding_grammar(B("ch@nked;a=b"), &name));
    testrun(!validate_tranfer_encoding_grammar(B(" ;a=b"), &name));

    // whitespace between name and ; is not part of the name
    name = (ov_memory_pointer){0};
    const char *in = "chunked \t;a=b";
    testrun(validate_tranfer_encoding_grammar((const uint8_t *)in, strlen(in),
                                              &name));
    testrun(name.start == (const uint8_t *)in);
    testrun(7 == name.length);

    // whitespace between a value and the next ;
    name = (ov_memory_pointer){0};
    in = "gzip;a=b \t; c = \"d\"";
    testrun(validate_tranfer_encoding_grammar((const uint8_t *)in, strlen(in),
                                              &name));
    testrun(4 == name.length);
    testrun(validate_tranfer_encoding_grammar((const uint8_t *)in, strlen(in),
                                              NULL));
    // value of whitespace only in front of ;
    testrun(!validate_tranfer_encoding_grammar(B("gzip;a= ;c=d"), NULL));
    testrun(!validate_tranfer_encoding_grammar(B("gzip;a=b;c=(d)"), NULL));

    /* chunk extension */

    testrun(!check_chunk_extension_grammar(B("a=b")));
    testrun(check_chunk_extension_grammar(B(";ab")));
    testrun(!check_chunk_extension_grammar(B(";")));
    testrun(!check_chunk_extension_grammar(B(";a=")));
    testrun(!check_chunk_extension_grammar(B(";a=b;")));
    testrun(check_chunk_extension_grammar(B(";a=b;c")));
    testrun(!check_chunk_extension_grammar(B(";a b=c")));
    testrun(check_chunk_extension_grammar(B(";a=b;c=\"d e\"")));

    /* is chunked */

    testrun(!is_chunked(NULL));
    testrun(!is_chunked(&(ov_memory_pointer){.length = 7}));
    testrun(is_chunked(
        &(ov_memory_pointer){.start = (uint8_t *)"CHUNKED", .length = 7}));
    testrun(!is_chunked(
        &(ov_memory_pointer){.start = (uint8_t *)"chunked", .length = 6}));
    testrun(!is_chunked(
        &(ov_memory_pointer){.start = (uint8_t *)"chunkedx", .length = 8}));

    /* content length */

    size_t out = 0;
    ov_http_header header = {.value = {.start = (uint8_t *)" \t42 \t",
                                       .length = 6}};

    testrun(!parse_content_length(NULL, &out));
    testrun(!parse_content_length(&header, NULL));
    testrun(!parse_content_length(&(ov_http_header){0}, &out));
    testrun(parse_content_length(&header, &out));
    testrun(42 == out);

    header.value.length = 2;
    testrun(!parse_content_length(&header, &out)); // whitespace only

    header.value = (ov_memory_pointer){.start = (uint8_t *)"4 2", .length = 3};
    testrun(!parse_content_length(&header, &out));
    header.value = (ov_memory_pointer){.start = (uint8_t *)"+42", .length = 3};
    testrun(!parse_content_length(&header, &out));
    header.value = (ov_memory_pointer){
        .start = (uint8_t *)"99999999999999999999999999", .length = 26};
    testrun(!parse_content_length(&header, &out));
    testrun(42 == out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_chunk_size_line(void) {

    ov_http_message *msg = ov_http_message_create(
        (ov_http_message_config){.header.max_bytes_line = 10});
    testrun(msg);

    uint64_t size = 99;
    const uint8_t *next = NULL;
    const char *in = NULL;

    in = "1f;a=b\r\nX";
    testrun(OV_HTTP_PARSER_PROGRESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, 0, &size, &next));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, strlen(in), &size,
                                  &next));
    testrun(0x1f == size);
    testrun(next == (const uint8_t *)in + 8);

    // line end not complete
    size = 99;
    next = NULL;
    testrun(OV_HTTP_PARSER_PROGRESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, 7, &size, &next));
    testrun(99 == size);
    testrun(NULL == next);
    testrun(OV_HTTP_PARSER_PROGRESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, 3, &size, &next));

    // no line end: up to the max of a line only, and hex digit first
    testrun(OV_HTTP_PARSER_PROGRESS ==
            parse_chunk_size_line(msg, B("1234567890"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("12345678901"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("x1"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B(";a=b"), &size, &next));

    // line end behind the max of a line
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, B("1;a=bcdefg\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1;a=bcdefgh\r\n"), &size, &next));

    testrun(1 == size);
    size = 99;
    next = NULL;

    // no size, no hex, something between size and extension
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B(";a=b\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1g\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1 x;a=b\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1 \r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B(" 1;a=b\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1g;a=b\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1;\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1;a=\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1;a=\"x\r\n"), &size, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            parse_chunk_size_line(msg, B("1\rx"), &size, &next));
    testrun(99 == size);
    testrun(NULL == next);

    // without a max for the line
    msg->config.header.max_bytes_line = 0;
    testrun(OV_HTTP_PARSER_PROGRESS ==
            parse_chunk_size_line(msg, B("12345678901"), &size, &next));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, B("a;abcdefgh=ijklmnop\r\n"), &size,
                                  &next));
    testrun(10 == size);

    msg = ov_http_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_chunk_extension_rfc9112(void) {

    /*
     *  RFC 9112 7.1.1
     *
     *  chunk-ext = *( BWS ";" BWS chunk-ext-name
     *                 [ BWS "=" BWS chunk-ext-val ] )
     *
     *  The value is optional, a quoted value may contain ; and = and a
     *  recipient MUST accept the bad whitespace.
     */

    // name without value
    testrun(check_chunk_extension_grammar(B(";a")));
    testrun(check_chunk_extension_grammar(B(";a;b")));
    testrun(check_chunk_extension_grammar(B(";a;b=c;d")));
    testrun(check_chunk_extension_grammar(B(";a=b;c;d=\"e\"")));

    // ; = and an escaped quote within a quoted value
    testrun(check_chunk_extension_grammar(B(";a=\"x;y\"")));
    testrun(check_chunk_extension_grammar(B(";a=\"x=y\";b=c")));
    testrun(check_chunk_extension_grammar(B(";a=\"x\\\";y\";b")));
    testrun(check_chunk_extension_grammar(B(";a=\"\"")));

    // bad whitespace
    testrun(check_chunk_extension_grammar(B(" ;a=b")));
    testrun(check_chunk_extension_grammar(B(" \t; \ta \t= \tb \t; c")));
    testrun(check_chunk_extension_grammar(B(";a = \"b c\" ;d")));

    // no name
    testrun(!check_chunk_extension_grammar(B(";")));
    testrun(!check_chunk_extension_grammar(B(" ; ")));
    testrun(!check_chunk_extension_grammar(B(";=b")));
    testrun(!check_chunk_extension_grammar(B(";;a")));
    testrun(!check_chunk_extension_grammar(B(";a;")));
    testrun(!check_chunk_extension_grammar(B(";a;;b")));

    // = without value
    testrun(!check_chunk_extension_grammar(B(";a=")));
    testrun(!check_chunk_extension_grammar(B(";a= ")));
    testrun(!check_chunk_extension_grammar(B(";a=;b")));
    testrun(!check_chunk_extension_grammar(B(";a==b")));

    // quoted string without end, or with something behind it
    testrun(!check_chunk_extension_grammar(B(";a=\"x")));
    testrun(!check_chunk_extension_grammar(B(";a=\"x;y")));
    testrun(!check_chunk_extension_grammar(B(";a=\"x\\\"")));
    testrun(!check_chunk_extension_grammar(B(";a=\"x\"y")));
    testrun(!check_chunk_extension_grammar(B(";a=x\"y\"")));

    // control characters, and whitespace which is not BWS
    testrun(!check_chunk_extension_grammar(B(";a\x01")));
    testrun(!check_chunk_extension_grammar(B(";a=b\x7f")));
    testrun(!check_chunk_extension_grammar(B(";a=\"x\x01y\"")));
    testrun(!check_chunk_extension_grammar(B(";a\n=b")));
    testrun(!check_chunk_extension_grammar(B(";a\0b")));

    // whitespace is no separator of names, and none is allowed at the end
    testrun(!check_chunk_extension_grammar(B(";a b")));
    testrun(!check_chunk_extension_grammar(B(";a=b c")));
    testrun(!check_chunk_extension_grammar(B(";a ")));
    testrun(!check_chunk_extension_grammar(B(";a=b ")));
    testrun(!check_chunk_extension_grammar(B("a")));
    testrun(!check_chunk_extension_grammar(B(" a=b")));

    /* nothing is read behind the length given */

    size_t len = 0;
    uint8_t *exact = regression_exact(";a = \"b;", &len);
    testrun(exact);
    testrun(!check_chunk_extension_grammar(exact, len));
    testrun(check_chunk_extension_grammar(exact, 2));
    testrun(!check_chunk_extension_grammar(exact, 3));
    testrun(!check_chunk_extension_grammar(exact, 4));
    testrun(!check_chunk_extension_grammar(exact, 5));
    testrun(!check_chunk_extension_grammar(exact, 6));
    free(exact);

    /* the line of a chunk */

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    uint64_t size = 99;
    const uint8_t *next = NULL;
    const char *in = NULL;

    in = "1;a\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, strlen(in), &size,
                                  &next));
    testrun(1 == size);
    testrun((const uint8_t *)in + strlen(in) == next);

    in = "1f;a=\"x;y\"\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, strlen(in), &size,
                                  &next));
    testrun(31 == size);
    testrun((const uint8_t *)in + strlen(in) == next);

    in = "a ;a=b\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, strlen(in), &size,
                                  &next));
    testrun(10 == size);
    testrun((const uint8_t *)in + strlen(in) == next);

    in = "2 \t; a = b ; c\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            parse_chunk_size_line(msg, (const uint8_t *)in, strlen(in), &size,
                                  &next));
    testrun(2 == size);

    // a full message with these extensions
    msg = ov_http_message_free(msg);

    msg = message_with("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"
                       "3;a\r\nabc\r\n"
                       "2 ;b=\"x;y\"\r\nde\r\n"
                       "0;last\r\n\r\n",
                       (ov_http_message_config){0});
    testrun(msg);

    uint8_t *end = NULL;
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, &end));

    msg = ov_http_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_chunked_limits_and_progress(void) {

    const char *head = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    size_t head_len = strlen(head);

    char content[500] = {0};
    snprintf(content, sizeof(content), "%s%s", head,
             "3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n");

    ov_http_message *msg = message_with(content, (ov_http_message_config){0});
    testrun(msg);

    uint8_t *next = NULL;

    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(NULL, &next, NULL));
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, NULL, NULL));
    // no body set
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));

    // body outside of the buffer
    msg->body.start = msg->buffer->start - 1;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->body.start = msg->buffer->start + msg->buffer->length + 1;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));

    msg->body.start = msg->buffer->start + head_len;

    ov_buffer *buffer = msg->buffer;
    msg->buffer = NULL;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->buffer = buffer;

    uint8_t *start = msg->buffer->start;
    msg->buffer->start = NULL;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->buffer->start = start;
    testrun(NULL == next);

    /* limits of a config which is all 0 are the defaults */

    msg->config.body.max_bytes = 0;
    msg->config.chunk.max_bytes = 0;
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES == body_limit(msg));
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES == chunk_limit(msg));
    msg->config.chunk.max_bytes = 2;
    testrun(2 == chunk_limit(msg));
    msg->config.chunk.max_bytes = OV_HTTP_DEFAULT_MAX_BODY_BYTES + 1;
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES == chunk_limit(msg));
    msg->config.body.max_bytes = 100;
    testrun(100 == body_limit(msg));
    testrun(100 == chunk_limit(msg));

    // first chunk of 3 bytes above a chunk max of 2
    msg->config.chunk.max_bytes = 2;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    testrun(NULL == next);

    msg->config.chunk.max_bytes = 3;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(20 == msg->body.length);
    testrun(3 == msg->chunk.length);
    testrun(0 == memcmp("abc", msg->chunk.start, 3));

    // the body is 20 bytes: not within 19, within 20
    msg->config.body.max_bytes = 19;
    next = NULL;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    testrun(NULL == next);
    msg->config.body.max_bytes = 20;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(next == msg->buffer->start + msg->buffer->length);

    /* a progress which does not fit the message is not used, the body is
     * parsed from its start */

    ov_buffer other = {0};
    ov_http_parser_progress progress = {0};

    ov_http_parser_progress invalid[] = {
        // some other buffer
        {.buffer = &other, .body_offset = head_len, .offset = 8},
        // no buffer
        {.body_offset = head_len, .offset = 8},
        // no body offset
        {.buffer = msg->buffer, .offset = 8},
        // some other body offset
        {.buffer = msg->buffer, .body_offset = head_len + 1, .offset = 8},
        // offset behind the content
        {.buffer = msg->buffer, .body_offset = head_len, .offset = 21},
        // first chunk behind the offset
        {.buffer = msg->buffer,
         .body_offset = head_len,
         .offset = 8,
         .first_set = true,
         .first_offset = 9,
         .first_length = 0},
        // first chunk longer than the bytes parsed
        {.buffer = msg->buffer,
         .body_offset = head_len,
         .offset = 8,
         .first_set = true,
         .first_offset = 3,
         .first_length = 6},
    };

    testrun(!progress_valid(msg, NULL));

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        progress = invalid[i];
        testrun(!progress_valid(msg, &progress));

        next = NULL;
        msg->chunk = (ov_memory_pointer){0};
        testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, &progress));
        testrun(next == msg->buffer->start + msg->buffer->length);
        testrun(msg->chunk.start == msg->body.start + 3);
        testrun(3 == msg->chunk.length);
        testrun(NULL == progress.buffer);
        testrun(0 == progress.offset);
        testrun(!progress.first_set);
    }

    /* a valid one is used: the first chunk is the one of the progress, the
     * parsing goes on at its offset (the second chunk) */

    progress = (ov_http_parser_progress){.buffer = msg->buffer,
                                         .body_offset = head_len,
                                         .offset = 8,
                                         .first_set = true,
                                         .first_offset = 3,
                                         .first_length = 3};
    testrun(progress_valid(msg, &progress));
    msg->chunk = (ov_memory_pointer){0};
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, &progress));
    testrun(msg->chunk.start == msg->body.start + 3);
    testrun(3 == msg->chunk.length);
    testrun(20 == msg->body.length);
    testrun(NULL == progress.buffer);

    // without a first chunk set the first one parsed is the first
    progress = (ov_http_parser_progress){
        .buffer = msg->buffer, .body_offset = head_len, .offset = 8};
    testrun(progress_valid(msg, &progress));
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, &progress));
    testrun(msg->chunk.start == msg->body.start + 11);
    testrun(2 == msg->chunk.length);
    testrun(0 == memcmp("de", msg->chunk.start, 2));

    // within the trailer
    progress = (ov_http_parser_progress){.buffer = msg->buffer,
                                         .body_offset = head_len,
                                         .offset = 18,
                                         .trailer = true};
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, &progress));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(NULL == msg->chunk.start);

    msg = ov_http_message_free(msg);

    /* the size line itself is beyond the max of the body */

    snprintf(content, sizeof(content), "%s%s", head, "0000001\r\nx\r\n0\r\n\r\n");
    msg = message_with(content, (ov_http_message_config){0});
    testrun(msg);
    msg->body.start = msg->buffer->start + head_len;
    msg->config.body.max_bytes = 8;
    msg->config.chunk.max_bytes = 8;
    next = NULL;
    progress = (ov_http_parser_progress){.buffer = &other};
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, &progress));
    testrun(NULL == next);
    testrun(NULL == progress.buffer);
    // chunk data and its CRLF exceed the max
    msg->config.body.max_bytes = 11;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->config.body.max_bytes = 17;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(17 == msg->body.length);
    msg = ov_http_message_free(msg);

    /* trailer */

    snprintf(content, sizeof(content), "%s%s", head,
             "1\r\nx\r\n0\r\nA: b\r\nC: d\r\n\r\nGET");
    msg = message_with(content, (ov_http_message_config){0});
    testrun(msg);
    msg->body.start = msg->buffer->start + head_len;
    next = NULL;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));
    testrun(next == msg->buffer->start + msg->buffer->length - 3);
    testrun(23 == msg->body.length);

    // trailer above the max of the body
    msg->config.body.max_bytes = 22;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->config.body.max_bytes = 16;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->config.body.max_bytes = 23;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, NULL));

    // trailer incomplete: progress within the trailer
    msg->buffer->length -= 4;
    progress = (ov_http_parser_progress){0};
    testrun(OV_HTTP_PARSER_PROGRESS == parse_chunked(msg, &next, &progress));
    testrun(progress.buffer == msg->buffer);
    testrun(progress.trailer);
    testrun(head_len == progress.body_offset);
    testrun(progress.first_set);
    testrun(3 == progress.first_offset);
    testrun(1 == progress.first_length);
    testrun(21 == progress.offset);
    msg->buffer->length += 4;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_chunked(msg, &next, &progress));
    testrun(next == msg->buffer->start + msg->buffer->length - 3);
    testrun(1 == msg->chunk.length);
    testrun('x' == msg->chunk.start[0]);
    testrun(NULL == progress.buffer);
    msg = ov_http_message_free(msg);

    // trailer which is no header field, final line end broken
    snprintf(content, sizeof(content), "%s%s", head, "0\r\nno header\r\n\r\n");
    msg = message_with(content, (ov_http_message_config){0});
    testrun(msg);
    msg->body.start = msg->buffer->start + head_len;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    testrun(ov_buffer_set(msg->buffer, head, head_len));
    testrun(ov_buffer_push(msg->buffer, (uint8_t *)"0\r\n\rx", 5));
    msg->body.start = msg->buffer->start + head_len;
    testrun(OV_HTTP_PARSER_ERROR == parse_chunked(msg, &next, NULL));
    msg->buffer->length -= 1;
    testrun(OV_HTTP_PARSER_PROGRESS == parse_chunked(msg, &next, NULL));
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_with_transfer_and_body(void) {

    const char *one = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "1\r\nx\r\n0\r\n\r\n";

    uint8_t *next = NULL;

    /* transfer.max of 0 is the default, one above the limit is the limit */

    size_t max[] = {0, 1, 2, IMPL_MAX_TRANSFER_LIMIT + 1000};

    for (size_t i = 0; i < sizeof(max) / sizeof(max[0]); i++) {

        ov_http_message *msg = message_with(one, (ov_http_message_config){0});
        testrun(msg);
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_message(msg, &next));
        msg->config.transfer.max = max[i];
        next = NULL;
        msg->chunk = (ov_memory_pointer){0};
        testrun(OV_HTTP_PARSER_SUCCESS ==
                parse_with_transfer(msg, &next, NULL));
        testrun(next == msg->buffer->start + msg->buffer->length);
        testrun(1 == msg->chunk.length);
        testrun('x' == msg->chunk.start[0]);
        msg = ov_http_message_free(msg);
    }

    /* more encodings than transfer.max, more than one, not chunked */

    const char *two = "POST / HTTP/1.1\r\nTransfer-Encoding: gzip, chunked\r\n"
                      "\r\n1\r\nx\r\n0\r\n\r\n";

    ov_http_message *msg =
        message_with(two, (ov_http_message_config){.transfer.max = 1});
    testrun(msg);
    ov_memory_pointer array[3] = {0};
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));
    testrun(next == msg->buffer->start);
    testrun(OV_HTTP_PARSER_OOB ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 1));
    testrun(4 == array[0].length);
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    testrun(4 == array[0].length);
    testrun(0 == memcmp("gzip", array[0].start, 4));
    testrun(7 == array[1].length);
    testrun(0 == memcmp("chunked", array[1].start, 7));
    testrun(NULL == array[2].start);
    testrun(OV_HTTP_PARSER_ERROR == parse_with_transfer(msg, &next, NULL));
    msg->config.transfer.max = 5;
    testrun(OV_HTTP_PARSER_ERROR == parse_with_transfer(msg, &next, NULL));

    // a header without a value (not parsed from some buffer)
    size_t index = 0;
    ov_http_header *te = (ov_http_header *)ov_http_header_get_next(
        msg->header, msg->config.header.capacity, &index,
        OV_HTTP_KEY_TRANSFER_ENCODING);
    testrun(te);
    ov_memory_pointer value = te->value;
    te->value.length = 0;
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    te->value.start = NULL;
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(msg, array, 3));
    testrun(NULL == array[0].start);
    te->value = value;
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(NULL, array, 3));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_transfer_encodings(msg, NULL, 3));
    msg = ov_http_message_free(msg);

    const char *not_chunked[] = {
        "POST / HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunke\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunkedd\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked,\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nTransfer-Encoding: ,chunked\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n"
        "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n"
        "Content-Length: 5\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nContent-Length: 5\r\n"
        "Content-Length: 5\r\n\r\n0\r\n\r\n",
        "POST / HTTP/1.1\r\nContent-Length: 0x5\r\n\r\n0\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(not_chunked) / sizeof(not_chunked[0]); i++) {

        msg = message_with(not_chunked[i], (ov_http_message_config){0});
        testrun(msg);
        next = NULL;
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_message(msg, &next));
        testrun(next == msg->buffer->start);
        msg = ov_http_message_free(msg);
    }

    /* parse body */

    msg = message_with("POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nabcdeXY",
                       (ov_http_message_config){0});
    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, &next));
    testrun(next == msg->buffer->start + msg->buffer->length - 2);
    uint8_t *body = (uint8_t *)msg->body.start;
    testrun(body == next - 5);

    testrun(OV_HTTP_PARSER_ERROR == parse_body(NULL, &next, NULL));
    testrun(OV_HTTP_PARSER_ERROR == parse_body(msg, NULL, NULL));
    next = NULL;
    testrun(OV_HTTP_PARSER_ERROR == parse_body(msg, &next, NULL));
    next = msg->buffer->start - 1;
    testrun(OV_HTTP_PARSER_ERROR == parse_body(msg, &next, NULL));
    next = msg->buffer->start + msg->buffer->length + 1;
    testrun(OV_HTTP_PARSER_ERROR == parse_body(msg, &next, NULL));

    ov_buffer *buffer = msg->buffer;
    next = body;
    msg->buffer = NULL;
    testrun(OV_HTTP_PARSER_ERROR == parse_body(msg, &next, NULL));
    msg->buffer = buffer;
    uint8_t *start = buffer->start;
    buffer->start = NULL;
    testrun(OV_HTTP_PARSER_ERROR == parse_body(msg, &next, NULL));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));
    testrun(NULL == next);
    buffer->start = start;
    testrun(body == msg->body.start);

    next = body;
    testrun(OV_HTTP_PARSER_SUCCESS == parse_body(msg, &next, NULL));
    testrun(next == body + 5);
    testrun(5 == msg->body.length);

    // body starts at the end of the buffer, nothing of it received
    next = msg->buffer->start + msg->buffer->length;
    ov_http_parser_progress progress = {0};
    testrun(OV_HTTP_PARSER_PROGRESS == parse_body(msg, &next, &progress));
    testrun(msg->buffer->length + 5 == progress.need);
    testrun(next == msg->buffer->start + msg->buffer->length);

    msg = ov_http_message_free(msg);

    /* status line incomplete: in progress up to the max of a line */

    msg = message_with("HTTP/1.1 200 abcdefghijklmnopqrstuvwxyz",
                       (ov_http_message_config){.header.max_bytes_line = 40});
    testrun(msg);
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_message(msg, &next));
    msg->config.header.max_bytes_line = 33;
    next = NULL;
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));
    testrun(next == msg->buffer->start);
    // no max for a line
    msg->config.header.max_bytes_line = 0;
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_message(msg, &next));
    msg = ov_http_message_free(msg);

    /* request line incomplete: bounded by the method and URI limits, not by
     * the max of a line, as a complete one is not either */

    msg = message_with("GET /abcdefghijklmnopqrstuvwxyz HT",
                       (ov_http_message_config){.header.max_bytes_line = 33});
    testrun(msg);
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_message(msg, &next));
    msg = ov_http_message_free(msg);

    msg = message_with("GET /abcdefghijklmnopqrstuvwxyz HTTP/1.1\r\n\r\n",
                       (ov_http_message_config){.header.max_bytes_line = 33});
    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, &next));
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_message_without_config(void) {

    /* A message which was not created by ov_http_message_create or one of
     * the pop functions, with a config of zeros: it was parsed without a
     * limit for a line. The defaults are used, as everywhere else. */

    const size_t capacity = 4;

    char content[IMPL_DEFAULT_MAX_HEADER_LINE + 200] = {0};
    size_t len = 0;

    // a header line of more than the default max
    len += (size_t)snprintf(content + len, sizeof(content) - len,
                            "GET / HTTP/1.1\r\nx:");
    memset(content + len, 'a', IMPL_DEFAULT_MAX_HEADER_LINE + 10);
    len += IMPL_DEFAULT_MAX_HEADER_LINE + 10;
    len += (size_t)snprintf(content + len, sizeof(content) - len, "\r\n\r\n");

    ov_http_message *msg = calloc(
        1, sizeof(ov_http_message) + capacity * sizeof(ov_http_header));
    testrun(msg);

    msg->magic_byte = OV_HTTP_MESSAGE_MAGIC_BYTE;
    msg->config.header.capacity = capacity;
    msg->buffer = ov_buffer_create(sizeof(content));
    testrun(msg->buffer);
    testrun(ov_buffer_set(msg->buffer, content, len));

    uint8_t *next = NULL;
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));

    // the limits are the defaults, the header array is as it was created
    testrun(IMPL_DEFAULT_MAX_HEADER_LINE == msg->config.header.max_bytes_line);
    testrun(IMPL_DEFAULT_MAX_METHOD_NAME ==
            msg->config.header.max_bytes_method_name);
    testrun(OV_HTTP_DEFAULT_MAX_BODY_BYTES == msg->config.body.max_bytes);
    testrun(capacity == msg->config.header.capacity);

    // one which fits
    const char *fits = "GET / HTTP/1.1\r\nx:y\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, fits, strlen(fits)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    testrun(next == msg->buffer->start + msg->buffer->length);

    // limits which are set stay
    const char *line = "GET / HTTP/1.1\r\nx:yyyyyyyyyyyyyyyyyyyy\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, line, strlen(line)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));
    msg->config.header.max_bytes_line = 10;
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, &next));
    testrun(10 == msg->config.header.max_bytes_line);

    msg->buffer = ov_buffer_free(msg->buffer);
    free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pop_resume_and_pop_at_states(void) {

    ov_http_message_config config = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
    ov_http_parser_progress progress = {0};
    ov_http_message *msg = NULL;

    /* pop resume */

    // empty buffer: in progress, no message, buffer unchanged
    ov_buffer *input = ov_buffer_create(100);
    ov_buffer *in = input;
    testrun(input);
    testrun(NULL == ov_http_message_pop_resume(&in, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(in == input);

    // not a buffer
    char nobuffer[sizeof(ov_buffer)] = {0};
    in = (ov_buffer *)nobuffer;
    state = OV_HTTP_PARSER_SUCCESS;
    testrun(NULL == ov_http_message_pop_resume(&in, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(in == (ov_buffer *)nobuffer);
    in = input;

    testrun(NULL == ov_http_message_pop_resume(NULL, &config, &progress, &state));
    testrun(NULL == ov_http_message_pop_resume(&in, NULL, &progress, &state));
    testrun(NULL == ov_http_message_pop_resume(&in, &config, &progress, NULL));

    // header capacity which wraps the size of the message
    const char *get = "GET /a HTTP/1.1\r\nHost: x\r\n\r\n";
    testrun(ov_buffer_set(input, get, strlen(get)));
    ov_http_message_config huge = {.header.capacity = SIZE_MAX / 8};
    state = OV_HTTP_PARSER_SUCCESS;
    progress.need = 5;
    testrun(NULL == ov_http_message_pop_resume(&in, &huge, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(in == input);
    testrun(0 == progress.need);
    testrun(strlen(get) == input->length);

    size_t offset = 0;
    state = OV_HTTP_PARSER_SUCCESS;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &huge, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(0 == offset);

    // success with a progress which is not chunked: reset
    progress.need = 5;
    msg = ov_http_message_pop_resume(&in, &config, &progress, &state);
    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(NULL == in);
    testrun(msg->buffer == input);
    testrun(0 == progress.need);
    msg = ov_http_message_free(msg);
    input = NULL;

    /* pop at */

    input = ov_buffer_create(500);
    testrun(input);
    testrun(ov_buffer_set(input, get, strlen(get)));

    // offset behind the content
    offset = input->length + 1;
    state = OV_HTTP_PARSER_SUCCESS;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(input->length + 1 == offset);

    // buffer without content pointer
    ov_buffer empty = {.magic_byte = OV_BUFFER_MAGIC_BYTE};
    offset = 0;
    testrun(NULL ==
            ov_http_message_pop_at(&empty, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);

    /* a message behind the offset: any progress is reset, not used */

    testrun(ov_buffer_push(input, (uint8_t *)"GET /b HTTP/1.1\r\nHo", 19));
    offset = strlen(get);
    progress = (ov_http_parser_progress){.need = 1000, .scanned = 5};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(msg);
    testrun(NULL == msg->buffer);
    testrun(strlen(get) == offset);
    testrun(0 == progress.need);
    testrun(0 == progress.scanned);
    msg = ov_http_message_free(msg);

    testrun(ov_buffer_push(input, (uint8_t *)"st: y\r\n\r\n", 9));
    msg = ov_http_message_pop_at(input, &offset, &config, NULL, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(input->length == offset);
    testrun(28 == msg->buffer->length);
    testrun(0 == memcmp("/b", msg->request.uri.start, 2));
    msg = ov_http_message_free(msg);

    /* at offset 0 with a body of known length: no parsing (no message)
     * before all of it arrived */

    const char *post = "POST /a HTTP/1.1\r\nContent-Length: 4\r\n\r\n";
    size_t post_len = strlen(post);
    testrun(ov_buffer_set(input, post, post_len));
    testrun(ov_buffer_push(input, (uint8_t *)"a", 1));

    offset = 0;
    progress = (ov_http_parser_progress){0};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(msg);
    testrun(post_len + 4 == progress.need);
    // the head is complete: no line of it is waited for
    testrun(0 == progress.scanned);
    testrun(0 == progress.line_start);
    msg = ov_http_message_free(msg);

    testrun(ov_buffer_push(input, (uint8_t *)"bc", 2));
    state = OV_HTTP_PARSER_ERROR;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(post_len + 4 == progress.need);

    testrun(ov_buffer_push(input, (uint8_t *)"dGE", 3));
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(post_len + 4 == offset);
    testrun(4 == msg->body.length);
    testrun(0 == memcmp("abcd", msg->body.start, 4));
    testrun(0 == progress.need);
    msg = ov_http_message_free(msg);

    /* at offset 0 within the head: parsed again with a line end only */

    testrun(ov_buffer_set(input, "GET /a HTTP/1.1\r\nHos", 20));
    offset = 0;
    progress = (ov_http_parser_progress){0};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(msg);
    testrun(20 == progress.scanned);
    testrun(17 == progress.line_start);
    msg = ov_http_message_free(msg);

    testrun(ov_buffer_push(input, (uint8_t *)"t: x", 4));
    state = OV_HTTP_PARSER_ERROR;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(24 == progress.scanned);
    testrun(17 == progress.line_start);

    // line end of a header line: not parsed again (only the start line and
    // the end of the head are), the next line starts behind it
    testrun(ov_buffer_push(input, (uint8_t *)"\r\nA", 3));
    state = OV_HTTP_PARSER_ERROR;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &config, &progress, &state));
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(27 == progress.scanned);
    testrun(26 == progress.line_start);

    // the line became too long without an end: parsed, which is the error
    ov_http_message_config small = {.header.max_bytes_line = 30};
    testrun(ov_buffer_push(input, (uint8_t *)": 0123456789012345678901234567",
                           30));
    state = OV_HTTP_PARSER_SUCCESS;
    testrun(NULL ==
            ov_http_message_pop_at(input, &offset, &small, &progress, &state));
    testrun(OV_HTTP_PARSER_ERROR == state);
    testrun(0 == progress.scanned);
    testrun(0 == progress.line_start);
    testrun(0 == offset);

    /* a progress which does not fit the input is not used */

    testrun(ov_buffer_set(input, get, strlen(get)));

    // scanned behind the content
    progress = (ov_http_parser_progress){.scanned = 1000, .line_start = 3};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(strlen(get) == offset);
    testrun(0 == progress.scanned);
    msg = ov_http_message_free(msg);

    // line start behind scanned
    offset = 0;
    progress = (ov_http_parser_progress){.scanned = 28, .line_start = 29};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(strlen(get) == offset);
    msg = ov_http_message_free(msg);

    // scanned behind the content of an incomplete head: the line start is
    // searched within the whole input
    testrun(ov_buffer_set(input, "GET /a HTTP/1.1\r\nHos", 20));
    offset = 0;
    progress = (ov_http_parser_progress){.scanned = 1000, .line_start = 19};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(msg);
    testrun(20 == progress.scanned);
    testrun(17 == progress.line_start);
    msg = ov_http_message_free(msg);

    // no line end at all within the input: line starts at 0
    testrun(ov_buffer_set(input, "GET /a HT", 9));
    progress = (ov_http_parser_progress){0};
    msg = ov_http_message_pop_at(input, &offset, &config, &progress, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(msg);
    testrun(9 == progress.scanned);
    testrun(0 == progress.line_start);
    msg = ov_http_message_free(msg);

    // without progress: parsed each time
    msg = ov_http_message_pop_at(input, &offset, &config, NULL, &state);
    testrun(OV_HTTP_PARSER_PROGRESS == state);
    testrun(msg);
    msg = ov_http_message_free(msg);

    testrun(NULL == ov_buffer_free(input));
    return testrun_log_success();
}

static ov_http_message *parse_string(const char *string) {

    ov_http_message_config config = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    ov_buffer *in = ov_buffer_from_string(string);
    if (!in)
        return NULL;

    ov_http_message *msg = ov_http_message_pop(&in, &config, &state);
    in = ov_buffer_free(in);

    if (OV_HTTP_PARSER_SUCCESS != state)
        msg = ov_http_message_free(msg);

    return msg;
}

/*----------------------------------------------------------------------------*/

static int check_pop_version_and_code(void) {

    /* Received: HTTP/1.x only, and status codes of 100 to 599 */

    const char *good[] = {"GET / HTTP/1.0\r\n\r\n", "GET / HTTP/1.1\r\n\r\n",
                          "HTTP/1.1 100 x\r\n\r\n",
                          "HTTP/1.1 599 x\r\nContent-Length: 0\r\n\r\n"};

    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        ov_http_message *msg = parse_string(good[i]);
        testrun(msg);
        msg = ov_http_message_free(msg);
    }

    const char *bad[] = {"GET / HTTP/2.0\r\n\r\n", "GET / HTTP/0.9\r\n\r\n",
                         "HTTP/2.0 200 x\r\n\r\n", "HTTP/1.1 000 x\r\n\r\n",
                         "HTTP/1.1 099 x\r\n\r\n", "HTTP/1.1 600 x\r\n\r\n"};

    ov_http_message_config config = {0};
    ov_http_parser_progress progress = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_SUCCESS;

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(!parse_string(bad[i]));

        ov_buffer *in = ov_buffer_from_string(bad[i]);
        testrun(in);
        size_t offset = 0;
        testrun(
            !ov_http_message_pop_at(in, &offset, &config, &progress, &state));
        testrun(OV_HTTP_PARSER_ERROR == state);
        testrun(0 == offset);
        in = ov_buffer_free(in);
    }

    // a message built (of any version) is parsed by parse_message
    ov_http_message *msg = ov_http_message_create(config);
    testrun(msg);
    const char *built = "HTTP/0.0 100 x\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, built, strlen(built)));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_body_until_close(void) {

    /* A response without Content-Length and Transfer-Encoding has a body
     * up to the close of the connection (RFC 9112 6.3) */

    testrun(!ov_http_message_body_until_close(NULL));

    struct {
        const char *string;
        bool until_close;
    } cases[] = {
        {"HTTP/1.1 200 OK\r\n\r\n", true},
        {"HTTP/1.0 404 Not Found\r\nX: y\r\n\r\n", true},
        {"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", false},
        {"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nab", false},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
         false},
        {"HTTP/1.1 101 Switching Protocols\r\n\r\n", false},
        {"HTTP/1.1 100 Continue\r\n\r\n", false},
        {"HTTP/1.1 204 No Content\r\n\r\n", false},
        {"HTTP/1.1 304 Not Modified\r\n\r\n", false},
        {"GET / HTTP/1.1\r\nHost: a\r\n\r\n", false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_http_message *msg = parse_string(cases[i].string);
        testrun(msg);
        testrun(cases[i].until_close == ov_http_message_body_until_close(msg));

        // (parsed as before: complete, nothing of the body known)
        if (cases[i].until_close)
            testrun(0 == msg->body.length);

        msg = ov_http_message_free(msg);
    }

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

/* A chunked body in small pieces: the head is not parsed again with each of
 * them (64 kB of head and 1 MB of body in pieces of some bytes took minutes),
 * and the head has a limit. */
static int check_head_parsed_once(void) {

    ov_http_message_config config = {0};
    ov_http_parser_progress progress = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    const char *head = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    const char *body = "a\r\n0123456789\r\n3\r\nabc\r\n0\r\nX: y\r\n\r\n";
    const size_t len_head = strlen(head);
    const size_t len_body = strlen(body);

    ov_buffer *in = ov_buffer_create(4096);
    testrun(in);
    testrun(ov_buffer_push(in, (void *)head, len_head));

    // parsed: a message is returned, as incomplete as it is
    size_t parsed = 0;
    ov_http_message *msg = NULL;

    for (size_t i = 0; i < len_body; i++) {

        testrun(ov_buffer_push(in, (void *)(body + i), 1));

        size_t offset = 0;
        msg = ov_http_message_pop_at(in, &offset, &config, &progress, &state);

        if (i + 1 == len_body)
            break;

        testrun(OV_HTTP_PARSER_PROGRESS == state);
        testrun(0 == offset);

        if (msg)
            parsed++;

        msg = ov_http_message_free(msg);

        // all of the first chunk is waited for
        if ((i >= 2) && (i < 14))
            testrun(len_head + 15 == progress.need);
    }

    testrun(OV_HTTP_PARSER_SUCCESS == state);
    testrun(msg);
    testrun(len_body == msg->body.length);
    testrun(10 == msg->chunk.length);
    testrun(0 == memcmp("0123456789", msg->chunk.start, 10));
    msg = ov_http_message_free(msg);

    // (with lines and chunks, not with bytes)
    testrun(parsed < 3);

    // which limit a refused message is beyond, also behind another one
    static char uri[OV_HTTP_MAX_URI_BYTES + 100] = "GET /";
    memset(uri + 5, 'a', OV_HTTP_MAX_URI_BYTES);

    const struct {
        const char *text;
        ov_http_limit limit;
    } beyond[] = {
        {uri, OV_HTTP_LIMIT_URI},
        {"POST / HTTP/1.1\r\nContent-Length: 9999999\r\n\r\n",
         OV_HTTP_LIMIT_BODY},
        {"POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nfffffff\r\n",
         OV_HTTP_LIMIT_BODY},
        {"POST / HTTP/1.1\r\nContent-Length: x\r\n\r\n",
         OV_HTTP_LIMIT_NONE},
        {"G(T / HTTP/1.1\r\n\r\n", OV_HTTP_LIMIT_NONE}};

    const char *first = "GET / HTTP/1.1\r\n\r\n";

    for (size_t i = 0; i < 2 * sizeof(beyond) / sizeof(beyond[0]); i++) {

        testrun(ov_buffer_clear(in));
        progress = (ov_http_parser_progress){0};
        size_t offset = 0;

        if (i % 2)
            testrun(ov_buffer_push(in, (void *)first, strlen(first)));

        testrun(ov_buffer_push(in, (void *)beyond[i / 2].text,
                               strlen(beyond[i / 2].text)));

        if (i % 2) {
            msg = ov_http_message_pop_at(in, &offset, &config, &progress,
                                         &state);
            testrun(msg);
            testrun(OV_HTTP_LIMIT_NONE == progress.limit);
            msg = ov_http_message_free(msg);
        }

        testrun(!ov_http_message_pop_at(in, &offset, &config, &progress,
                                        &state));
        testrun(OV_HTTP_PARSER_ERROR == state);
        testrun(beyond[i / 2].limit == progress.limit);
    }

    // the limit of the head: many lines, none of which is too long
    config = ov_http_message_config_init(config);
    testrun(OV_HTTP_DEFAULT_MAX_HEAD_BYTES == config.header.max_bytes);
    config.header.max_bytes = 200;

    for (size_t lines = 1; lines < 20; lines++) {

        for (size_t complete = 0; complete < 2; complete++) {

            testrun(ov_buffer_clear(in));
            progress = (ov_http_parser_progress){0};
            testrun(ov_buffer_push(in, "GET / HTTP/1.1\r\n", 16));
            for (size_t i = 0; i < lines; i++)
                testrun(ov_buffer_push(in, "X-Name: abcdefgh\r\n", 18));
            if (complete)
                testrun(ov_buffer_push(in, "\r\n", 2));

            bool ok = in->length <= 200;
            size_t offset = 0;
            msg = ov_http_message_pop_at(in, &offset, &config, &progress,
                                         &state);
            testrun((ok ? (complete ? OV_HTTP_PARSER_SUCCESS
                                    : OV_HTTP_PARSER_PROGRESS)
                        : OV_HTTP_PARSER_ERROR) == state);
            msg = ov_http_message_free(msg);
        }
    }

    // two long lines fit always
    config = (ov_http_message_config){.header.max_bytes_line = 100000};
    testrun(200000 == ov_http_message_config_init(config).header.max_bytes);

    // a method as long as the longest one, not complete yet
    ov_http_message_config def =
        ov_http_message_config_init((ov_http_message_config){0});
    const char *options = "OPTIONS / HTTP/1.1\r\n\r\n";
    for (size_t i = 1; i <= strlen(options); i++) {
        testrun(ov_buffer_clear(in));
        progress = (ov_http_parser_progress){0};
        testrun(ov_buffer_push(in, (void *)options, i));
        size_t offset = 0;
        msg = ov_http_message_pop_at(in, &offset, &def, &progress, &state);
        testrun(((i == strlen(options)) ? OV_HTTP_PARSER_SUCCESS
                                        : OV_HTTP_PARSER_PROGRESS) == state);
        msg = ov_http_message_free(msg);
    }

    /* A URI near OV_HTTP_MAX_URI_BYTES is judged the same, however the
     * request line is split: accepted up to the limit, beyond it refused
     * as a URI too long (414), not as a line too long (431). */
    static char long_req[OV_HTTP_MAX_URI_BYTES + 100];
    const size_t uri_lengths[] = {
        OV_HTTP_MAX_URI_BYTES - 15, OV_HTTP_MAX_URI_BYTES - 14,
        OV_HTTP_MAX_URI_BYTES - 7,  OV_HTTP_MAX_URI_BYTES - 1,
        OV_HTTP_MAX_URI_BYTES,      OV_HTTP_MAX_URI_BYTES + 1,
        OV_HTTP_MAX_URI_BYTES + 50};
    const size_t steps[] = {0, 1000, 4096, OV_HTTP_MAX_URI_BYTES,
                            OV_HTTP_MAX_URI_BYTES + 1};

    for (size_t u = 0; u < sizeof(uri_lengths) / sizeof(uri_lengths[0]);
         u++) {

        size_t len = 0;
        memcpy(long_req, "GET /", 5);
        len = 5;
        memset(long_req + len, 'a', uri_lengths[u] - 1);
        len += uri_lengths[u] - 1;
        const char *tail = " HTTP/1.1\r\nHost: x\r\n\r\n";
        memcpy(long_req + len, tail, strlen(tail));
        len += strlen(tail);

        const bool ok = uri_lengths[u] <= OV_HTTP_MAX_URI_BYTES;

        for (size_t s = 0; s < sizeof(steps) / sizeof(steps[0]); s++) {

            const size_t step = (0 == steps[s]) ? len : steps[s];

            testrun(ov_buffer_clear(in));
            progress = (ov_http_parser_progress){0};
            state = OV_HTTP_PARSER_PROGRESS;

            size_t fed = 0;
            while ((fed < len) && (OV_HTTP_PARSER_PROGRESS == state)) {
                size_t k = (len - fed < step) ? len - fed : step;
                testrun(ov_buffer_push(in, long_req + fed, k));
                fed += k;
                size_t offset = 0;
                msg = ov_http_message_pop_at(in, &offset, &def, &progress,
                                             &state);
                if (OV_HTTP_PARSER_SUCCESS != state)
                    msg = ov_http_message_free(msg);
            }

            if (ok) {
                testrun(OV_HTTP_PARSER_SUCCESS == state);
                testrun(msg);
                testrun(uri_lengths[u] == msg->request.uri.length);
            } else {
                testrun(OV_HTTP_PARSER_ERROR == state);
                testrun(OV_HTTP_LIMIT_URI == progress.limit);
            }
            msg = ov_http_message_free(msg);
        }
    }

    in = ov_buffer_free(in);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_regression_http10_transfer_encoding(void) {

    /* RFC 9112 §6.1 / §6.3: HTTP/1.0 messages carrying Transfer-Encoding
     * MUST be rejected as a parse error to prevent request smuggling. */

    const char *cases[] = {
        "POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nbody\r\n0\r\n\r\n",
        "GET / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        "HTTP/1.0 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_http_message *msg =
            message_with(cases[i], (ov_http_message_config){0});
        testrun(msg);
        uint8_t *next = NULL;
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_message(msg, &next));
        msg = ov_http_message_free(msg);

        ov_buffer *buf = ov_buffer_from_string(cases[i]);
        testrun(buf);
        ov_http_message_config cfg = {0};
        ov_http_parser_state state = OV_HTTP_PARSER_SUCCESS;
        msg = ov_http_message_pop(&buf, &cfg, &state);
        testrun(NULL == msg);
        testrun(OV_HTTP_PARSER_ERROR == state);
        buf = ov_buffer_free(buf);
    }

    // HTTP/1.1 with Transfer-Encoding: chunked remains valid
    const char *ok = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"
                     "4\r\nbody\r\n0\r\n\r\n";
    ov_buffer *buf = ov_buffer_from_string(ok);
    testrun(buf);
    ov_http_message_config cfg = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
    ov_http_message *msg = ov_http_message_pop(&buf, &cfg, &state);
    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    msg = ov_http_message_free(msg);
    buf = ov_buffer_free(buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_chunked_trailer_limit(void) {

    const char *head = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";

    /* Exactly OV_HTTP_MAX_TRAILERS (64) trailer lines must succeed */
    ov_buffer *ok_buf = ov_buffer_create(4096);
    testrun(ok_buf);
    testrun(ov_buffer_push(ok_buf, (uint8_t *)head, strlen(head)));
    testrun(ov_buffer_push(ok_buf, (uint8_t *)"0\r\n", 3));
    for (size_t i = 0; i < OV_HTTP_MAX_TRAILERS; i++) {
        char line[32] = {0};
        int n = snprintf(line, sizeof(line), "X-T%zu: v\r\n", i);
        testrun(n > 0);
        testrun(ov_buffer_push(ok_buf, (uint8_t *)line, (size_t)n));
    }
    testrun(ov_buffer_push(ok_buf, (uint8_t *)"\r\n", 2));

    ov_http_message_config cfg = {0};
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;
    ov_http_message *msg = ov_http_message_pop(&ok_buf, &cfg, &state);
    testrun(msg);
    testrun(OV_HTTP_PARSER_SUCCESS == state);
    msg = ov_http_message_free(msg);
    ok_buf = ov_buffer_free(ok_buf);

    /* OV_HTTP_MAX_TRAILERS + 1 (65) trailer lines must be rejected (single-shot) */
    ov_buffer *bad_buf = ov_buffer_create(4096);
    testrun(bad_buf);
    testrun(ov_buffer_push(bad_buf, (uint8_t *)head, strlen(head)));
    testrun(ov_buffer_push(bad_buf, (uint8_t *)"0\r\n", 3));
    for (size_t i = 0; i < OV_HTTP_MAX_TRAILERS + 1; i++) {
        char line[32] = {0};
        int n = snprintf(line, sizeof(line), "X-T%zu: v\r\n", i);
        testrun(n > 0);
        testrun(ov_buffer_push(bad_buf, (uint8_t *)line, (size_t)n));
    }
    testrun(ov_buffer_push(bad_buf, (uint8_t *)"\r\n", 2));

    ov_buffer *stream_copy = ov_buffer_create(bad_buf->length);
    testrun(stream_copy);
    testrun(ov_buffer_set(stream_copy, bad_buf->start, bad_buf->length));

    state = OV_HTTP_PARSER_SUCCESS;
    msg = ov_http_message_pop(&bad_buf, &cfg, &state);
    testrun(NULL == msg);
    testrun(OV_HTTP_PARSER_ERROR == state);
    bad_buf = ov_buffer_free(bad_buf);

    /* Incremental / resumed parsing must also enforce OV_HTTP_MAX_TRAILERS */
    ov_buffer *inc = ov_buffer_create(4096);
    testrun(inc);
    size_t offset = 0;
    ov_http_parser_progress progress = {0};
    bool rejected = false;
    for (size_t i = 0; i < stream_copy->length; i++) {
        testrun(ov_buffer_push(inc, stream_copy->start + i, 1));
        state = OV_HTTP_PARSER_SUCCESS;
        msg = ov_http_message_pop_at(inc, &offset, &cfg, &progress, &state);
        if (OV_HTTP_PARSER_ERROR == state) {
            testrun(NULL == msg);
            rejected = true;
            break;
        }
        testrun(OV_HTTP_PARSER_PROGRESS == state);
        msg = ov_http_message_free(msg);
    }
    testrun(rejected);
    inc = ov_buffer_free(inc);
    stream_copy = ov_buffer_free(stream_copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state status_pop(const char *text, size_t length,
                                       size_t step) {

    ov_http_message_config cfg = {.header.capacity = 32,
                                  .header.max_bytes_method_name = 32,
                                  .header.max_bytes_line = 2048,
                                  .buffer.default_size = 512,
                                  .buffer.max_bytes_recache = 4096};

    ov_http_parser_state state = OV_HTTP_PARSER_PROGRESS;

    if (0 == step) {

        ov_buffer *buffer = ov_buffer_create(length);
        if (!buffer) return OV_HTTP_PARSER_ABSENT;
        memcpy(buffer->start, text, length);
        buffer->length = length;
        state = OV_HTTP_PARSER_ERROR;
        ov_http_message *msg = ov_http_message_pop(&buffer, &cfg, &state);
        ov_http_message_free(msg);
        ov_buffer_free(buffer);
        return state;
    }

    ov_buffer *stream = ov_buffer_create(64);
    ov_http_parser_progress progress = {0};

    for (size_t off = 0;
         stream && (off < length) && (OV_HTTP_PARSER_PROGRESS == state);
         off += step) {

        size_t chunk = (length - off < step) ? (length - off) : step;
        if (!ov_buffer_push(stream, (uint8_t *)text + off, chunk)) {
            state = OV_HTTP_PARSER_ABSENT;
            break;
        }
        ov_http_message *msg =
            ov_http_message_pop_resume(&stream, &cfg, &progress, &state);
        ov_http_message_free(msg);
        if (!stream) stream = ov_buffer_create(64);
    }

    ov_buffer_free(stream);
    return state;
}

/* A status line beyond max_bytes_line is refused whether it arrives at once
 * or in parts (up to 4.6.6 only an incomplete one was checked) */
int test_regression_status_line_limit(void) {

    const size_t steps[] = {0, 1, 7, 100, 2047, 2048, 2049, 3000};
    char *text = calloc(1, 4096);
    testrun(text);

    for (size_t line = 2040; line <= 2056; line++) {

        int n = snprintf(text, 4096, "HTTP/1.1 200 ");
        testrun(0 < n);
        memset(text + n, 'A', line - (size_t)n);
        size_t len = line;
        len += (size_t)snprintf(text + len, 4096 - len,
                                "\r\nContent-Length: 0\r\n\r\n");

        ov_http_parser_state expect =
            (line <= 2048) ? OV_HTTP_PARSER_SUCCESS : OV_HTTP_PARSER_ERROR;

        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            testrun(expect == status_pop(text, len, steps[i]));
        }
    }

    free(text);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(check_validate_tranfer_encoding_grammar);
    testrun_test(check_check_chunk_extension_grammar);
    testrun_test(check_parse_chunked);
    testrun_test(test_ov_http_pointer_parse_transfer_encodings);
    testrun_test(test_ov_http_pointer_parse_message);
    testrun_test(test_regression_chunked_last_chunk);
    testrun_test(test_regression_chunked_all_chunks);
    testrun_test(test_regression_chunk_max_bytes);
    testrun_test(test_regression_content_length);
    testrun_test(test_regression_transfer_encoding);
    testrun_test(test_ov_http_message_pop);
    testrun_test(test_regression_body_limit_content_length);
    testrun_test(test_regression_body_limit_chunked);
    testrun_test(test_regression_chunked_resume);
    testrun_test(test_ov_http_message_pop_at);
    testrun_test(test_ov_http_message_pop_at_bytewise);
    testrun_test(check_transfer_grammar_details);
    testrun_test(check_parse_chunk_size_line);
    testrun_test(check_chunk_extension_rfc9112);
    testrun_test(check_parse_chunked_limits_and_progress);
    testrun_test(check_parse_with_transfer_and_body);
    testrun_test(check_pop_resume_and_pop_at_states);
    testrun_test(check_parse_message_without_config);
    testrun_test(check_head_parsed_once);
    testrun_test(check_body_until_close);
    testrun_test(check_pop_version_and_code);
    testrun_test(test_regression_http10_transfer_encoding);
    testrun_test(test_regression_chunked_trailer_limit);
    testrun_test(test_regression_status_line_limit);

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
