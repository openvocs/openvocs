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
        @file           ov_sip_replay_test.c

        Tests of reading the log of ov_sip_replay.

        ------------------------------------------------------------------------
*/

#define main ov_sip_replay_main
#include "ov_sip_replay.c"
#undef main

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static FILE *input_from(const char *content, size_t len) {

    outstream = stderr;
    err_outstream = fopen("/dev/null", "w");
    if (!err_outstream)
        return NULL;

    input_eof = false;
    line_pending = false;
    line[0] = 0;
    line_len = 0;

    FILE *f = tmpfile();
    if (!f)
        return NULL;

    fwrite(content, 1, len, f);
    rewind(f);
    return f;
}

/*----------------------------------------------------------------------------*/

static void input_close(FILE *f) {

    fclose(f);
    fclose(err_outstream);
    err_outstream = stderr;
}

/*----------------------------------------------------------------------------*/

#define MSG1 "INVITE sip:a SIP/2.0\r\nVia: x\r\n\r\n"
#define MSG2 "BYE sip:a SIP/2.0\r\n\r\n"
#define MSG3 "ACK sip:a SIP/2.0\r\n\r\n"

int check_get_next_message(void) {

    const char *log = "#1<RCV>\n" MSG1 "#2<SND>\n" MSG2 "#3<RCV>\n" MSG3;

    char first_line[10000] = {0};

    FILE *in = input_from(log, strlen(log));
    testrun(in);

    ov_buffer *msg = get_next_message(in, first_line);
    testrun(msg);
    testrun(strlen(MSG1) == msg->length);
    testrun(0 == memcmp(MSG1, msg->start, msg->length));
    testrun(0 == strcmp(first_line, "INVITE sip:a SIP/2.0\r\n"));
    msg = ov_buffer_free(msg);

    // the SND one is skipped, the last one ends at EOF and was not sent
    msg = get_next_message(in, first_line);
    testrun(msg);
    testrun(strlen(MSG3) == msg->length);
    testrun(0 == memcmp(MSG3, msg->start, msg->length));
    msg = ov_buffer_free(msg);

    // EOF ended the program, now the caller
    testrun(NULL == get_next_message(in, first_line));
    input_close(in);

    // received one after the other: each second one was lost
    const char *received = "#1<RCV>\n" MSG1 "#2<RCV>\n" MSG2 "#3<RCV>\n" MSG3
                           "#4<SND>\n" MSG1 "#5<SND>\n" MSG2 "\n#6<RCV>\n" MSG1;
    const char *expected[] = {MSG1, MSG2, MSG3, MSG1};
    in = input_from(received, strlen(received));
    testrun(in);

    for (size_t i = 0; i < 4; i++) {
        msg = get_next_message(in, first_line);
        testrun(msg);
        testrun(strlen(expected[i]) == msg->length);
        testrun(0 == memcmp(expected[i], msg->start, msg->length));
        msg = ov_buffer_free(msg);
    }

    testrun(NULL == get_next_message(in, first_line));
    input_close(in);

    // empty input
    in = input_from("", 0);
    testrun(in);
    testrun(NULL == get_next_message(in, first_line));
    input_close(in);

    // no message to replay at all
    const char *snd = "#2<SND>\n" MSG2;
    in = input_from(snd, strlen(snd));
    testrun(in);
    testrun(NULL == get_next_message(in, first_line));
    input_close(in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_long_message(void) {

    /* 2 MB of header lines: more than the array of 1 MB on the stack the
     * message was copied to without check */

    const char *header = "X-Long: 0123456789012345678901234567890123456789\r\n";
    size_t header_len = strlen(header);
    size_t count = 2 * 1000 * 1000 / header_len;

    size_t size = 20 + count * header_len + 2;
    char *log = calloc(1, size + 1);
    testrun(log);

    strcpy(log, "#1<RCV>\n");
    size_t pos = strlen(log);

    for (size_t i = 0; i < count; i++) {
        memcpy(log + pos, header, header_len);
        pos += header_len;
    }

    memcpy(log + pos, "\r\n", 2);
    pos += 2;

    FILE *in = input_from(log, pos);
    testrun(in);

    ov_buffer *msg = get_next_message(in, NULL);
    testrun(msg);
    testrun(count * header_len + 2 == msg->length);
    msg = ov_buffer_free(msg);

    input_close(in);
    free(log);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_read_line_max(void) {

    /* A line of the maximum length: its terminal zero was written behind
     * the buffer line */

    size_t len = max_line_len - 1;
    char *content = calloc(1, len + 1);
    testrun(content);
    memset(content, 'a', len - 1);
    content[len - 1] = '\n';

    FILE *in = input_from(content, len);
    testrun(in);

    testrun(len == read_line(in));
    testrun(0 == line[len]);
    testrun('\n' == line[len - 1]);

    input_close(in);
    free(content);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_line_to_state(void) {

    const char *lines = "#123<RCV>\n#9<SND>\n#<RCV>\n#1<XYZ>\n#1<R\n";
    FILE *in = input_from(lines, strlen(lines));
    testrun(in);

    read_line(in);
    testrun(RCV == line_to_state());
    read_line(in);
    testrun(SND == line_to_state());
    read_line(in);
    testrun(INVALID == line_to_state());
    read_line(in);
    testrun(INVALID == line_to_state());
    read_line(in);
    testrun(INVALID == line_to_state());

    input_close(in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(check_get_next_message);
    testrun_test(check_long_message);
    testrun_test(check_read_line_max);
    testrun_test(check_line_to_state);

    return testrun_counter;
}

testrun_run(all_tests);
