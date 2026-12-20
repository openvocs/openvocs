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
        @file           ov_log_format_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        ------------------------------------------------------------------------
*/
#include "ov_log_format.c"
#include <ov_arch/testrun.h>

#include <limits.h>
#include <stdint.h>

/*----------------------------------------------------------------------------*/

static bool helper_vtext(ov_log_text_buf *tb, char const *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static bool helper_vtext(ov_log_text_buf *tb, char const *fmt, ...) {

    va_list ap;
    va_start(ap, fmt);
    bool ok = ov_log_format_vtext(tb, fmt, ap);
    va_end(ap);
    return ok;
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_buf(void) {

    ov_log_buf buf;
    ov_log_buf_init(&buf);
    testrun(!buf.heap);
    testrun(0 == buf.len);
    testrun(OV_LOG_LINE_STACK_SIZE == buf.cap);

    /* Null / zero-length guards */
    ov_log_buf_init(NULL);
    ov_log_buf_reset(NULL);
    ov_log_buf_clear(NULL);
    testrun(!ov_log_buf_append(NULL, "a", 1));
    testrun(!ov_log_buf_append(&buf, NULL, 1));
    testrun(ov_log_buf_append(&buf, NULL, 0));
    testrun(!ov_log_buf_append_str(&buf, NULL));

    /* Stack fast-path stays off the heap */
    testrun(ov_log_buf_append_str(&buf, "hello"));
    testrun(ov_log_buf_append_char(&buf, ' '));
    testrun(ov_log_buf_append(&buf, "world", 5));
    testrun(!buf.heap);
    testrun(11 == buf.len);
    testrun(0 == strcmp(buf.data, "hello world"));

    /* Overflow guard */
    testrun(!ov_log_buf_append(&buf, "x", SIZE_MAX));

    /* Spill to heap and multiple geometric reallocs */
    char chunk[600];
    memset(chunk, 'A', sizeof(chunk));
    for (int i = 0; i < 6; i++) {
        testrun(ov_log_buf_append(&buf, chunk, sizeof(chunk)));
    }
    testrun(buf.heap);
    testrun(11 + 6 * sizeof(chunk) == buf.len);
    testrun('\0' == buf.data[buf.len]);

    /* Reset keeps allocated capacity, clear frees back to stack */
    ov_log_buf_reset(&buf);
    testrun(0 == buf.len);
    testrun(buf.heap);

    ov_log_buf_clear(&buf);
    testrun(!buf.heap);
    testrun(0 == buf.len);
    testrun(buf.data == buf.stack);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_utf8_sequence_length(void) {

    testrun(0 == ov_log_utf8_sequence_length(NULL));
    testrun(1 == ov_log_utf8_sequence_length((const unsigned char *)"A"));
    testrun(1 == ov_log_utf8_sequence_length((const unsigned char *)"\x7f"));

    /* Valid 2-, 3-, 4-byte UTF-8 */
    testrun(2 == ov_log_utf8_sequence_length((const unsigned char *)"\xc3\xb6"));
    testrun(3 ==
            ov_log_utf8_sequence_length((const unsigned char *)"\xe2\x82\xac"));
    testrun(4 == ov_log_utf8_sequence_length(
                     (const unsigned char *)"\xf0\x9f\x98\x80"));

    /* Invalid: lone continuation, truncated, overlong, surrogate, > U+10FFFF */
    testrun(0 == ov_log_utf8_sequence_length((const unsigned char *)"\x80"));
    testrun(0 == ov_log_utf8_sequence_length((const unsigned char *)"\xc3"));
    testrun(0 == ov_log_utf8_sequence_length((const unsigned char *)"\xe2\x82"));
    testrun(0 == ov_log_utf8_sequence_length(
                     (const unsigned char *)"\xf0\x9f\x98"));
    testrun(0 == ov_log_utf8_sequence_length((const unsigned char *)"\xc0\xaf"));
    testrun(0 == ov_log_utf8_sequence_length(
                     (const unsigned char *)"\xe0\x80\xaf"));
    testrun(0 == ov_log_utf8_sequence_length(
                     (const unsigned char *)"\xed\xa0\x80"));
    testrun(0 == ov_log_utf8_sequence_length(
                     (const unsigned char *)"\xed\xbf\xbf"));
    testrun(0 == ov_log_utf8_sequence_length(
                     (const unsigned char *)"\xf4\x90\x80\x80"));
    testrun(0 == ov_log_utf8_sequence_length((const unsigned char *)"\xf8\x88"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_format_vtext(void) {

    ov_log_text_buf tb = {0};

    /* Null guards */
    testrun(!helper_vtext(NULL, "x"));
    testrun(!helper_vtext(&tb, NULL));
    ov_log_text_buf_clear(NULL);

    /* Short message uses stack fast-path & strips trailing CR/LF */
    testrun(helper_vtext(&tb, "hello %d\r\n\n", 42));
    testrun(!tb.heap);
    testrun(0 == strcmp(tb.data, "hello 42"));
    testrun(8 == tb.len);
    ov_log_text_buf_clear(&tb);

    /* Medium message (> 512, <= 10000) spills to heap without truncation */
    char med[1200];
    memset(med, 'm', sizeof(med) - 1);
    med[sizeof(med) - 1] = '\0';
    testrun(helper_vtext(&tb, "%s\n", med));
    testrun(tb.heap);
    testrun(sizeof(med) - 1 == tb.len);
    testrun(0 == strcmp(tb.data, med));
    ov_log_text_buf_clear(&tb);

    /* Truncation cutting mid-3-byte and mid-4-byte UTF-8 drops partial sequence */
    char big[OV_LOG_MESSAGE_MAX_CHARS + 32];
    memset(big, 'a', OV_LOG_MESSAGE_MAX_CHARS - 2);
    memcpy(big + OV_LOG_MESSAGE_MAX_CHARS - 2, "\xe2\x82\xac", 4);
    testrun(helper_vtext(&tb, "%s", big));
    testrun(tb.heap);
    testrun(NULL != strstr(tb.data, "aa" OV_LOG_TRUNCATED_MARK));
    testrun(NULL == strchr(tb.data, '\xe2'));
    ov_log_text_buf_clear(&tb);

    memset(big, 'b', OV_LOG_MESSAGE_MAX_CHARS - 3);
    memcpy(big + OV_LOG_MESSAGE_MAX_CHARS - 3, "\xf0\x9f\x98\x80", 5);
    testrun(helper_vtext(&tb, "%s", big));
    testrun(tb.heap);
    testrun(NULL != strstr(tb.data, "bb" OV_LOG_TRUNCATED_MARK));
    testrun(NULL == strchr(tb.data, '\xf0'));
    ov_log_text_buf_clear(&tb);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_format_plain_and_json(void) {

    ov_log_buf buf;
    ov_log_buf_init(&buf);

    /* Null guards */
    testrun(!ov_log_format_plain_text(NULL, OV_LOG_INFO, "f.c", "fn", 1, "x"));
    testrun(!ov_log_format_plain_text(&buf, OV_LOG_INFO, NULL, "fn", 1, "x"));
    testrun(!ov_log_format_plain_text(&buf, OV_LOG_INFO, "f.c", NULL, 1, "x"));
    testrun(!ov_log_format_plain_text(&buf, OV_LOG_INFO, "f.c", "fn", 1, NULL));
    testrun(!ov_log_format_json(NULL, OV_LOG_INFO, "f.c", "fn", 1, "x"));
    testrun(!ov_log_format_json(&buf, OV_LOG_INFO, NULL, "fn", 1, "x"));

    /* C1 terminal control sequence (U+009B = 0xC2 0x9B = 8-bit CSI) escaped */
    const size_t big_line = (size_t)INT_MAX + 12345ULL;
    testrun(ov_log_format_plain_text(
        &buf, OV_LOG_WARNING, "mod.c", "fn", big_line,
        "csi \xc2\x9b" "31m c1end \xc2\x80 ok \xc3\xb6"));
    testrun(!buf.heap);
    testrun(NULL != strstr(buf.data, " [warning] - mod.c:"));
    char line_needle[64];
    snprintf(line_needle, sizeof(line_needle), ":%zu (fn): ", big_line);
    testrun(NULL != strstr(buf.data, line_needle));
    testrun(NULL != strstr(buf.data, "csi \\xC2\\x9B31m c1end \\xC2\\x80 ok \xc3\xb6\n"));

    /* Bytes which are no UTF-8, the 8-bit CSI as well */
    testrun(ov_log_format_plain_text(&buf, OV_LOG_INFO, "a.c", "f", 1,
                                     "a\x9b" "31m \xe2\x82 \xe2\x82\xac \xff"));
    testrun(NULL != strstr(buf.data, "a\\x9B31m \\xE2\\x82 \xe2\x82\xac \\xFF\n"));

    /* Invalid level falls back to "invalid" label */
    testrun(ov_log_format_plain_text(&buf, (ov_log_level)999, "a.c", "f", 1,
                                     "hi"));
    testrun(NULL != strstr(buf.data, " [invalid] - a.c:1 (f): hi\n"));

    /* JSON formatting with size_t line > INT_MAX & heap spill */
    char long_msg[2048];
    memset(long_msg, '"', sizeof(long_msg) - 1);
    long_msg[sizeof(long_msg) - 1] = '\0';

    testrun(ov_log_format_entry(&buf, OV_LOG_JSON, OV_LOG_ERR, "a.c", "fn",
                                big_line, long_msg));
    testrun(buf.heap);
    snprintf(line_needle, sizeof(line_needle), "\"LINE\" : %zu,", big_line);
    testrun(NULL != strstr(buf.data, line_needle));
    testrun(NULL != strstr(buf.data, "\"PRIO\" : 3,"));
    testrun(NULL != strstr(buf.data, "\\\"\\\"\\\""));

    ov_log_buf_clear(&buf);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static int test_ov_log_buf_uninitialized(void) {

    /* A buffer which was never initialized has no storage: nothing is
     * appended, nothing is touched */
    ov_log_buf buf;
    memset(&buf, 0, sizeof(buf));

    ov_log_buf_reset(&buf);
    testrun(0 == buf.len);
    testrun(NULL == buf.data);

    testrun(!ov_log_buf_append(&buf, "abc", 3));
    testrun(!ov_log_buf_append_str(&buf, "abc"));
    testrun(!ov_log_buf_append_char(&buf, 'a'));
    testrun(!ov_log_buf_append_char(NULL, 'a'));
    testrun(0 == buf.len);
    testrun(NULL == buf.data);

    /* Formatting into it fails - and leaves a usable, empty buffer */
    testrun(!ov_log_format_json(&buf, OV_LOG_INFO, "f.c", "fn", 1, "x"));
    testrun(buf.data == buf.stack);
    testrun(0 == buf.len);
    testrun(OV_LOG_LINE_STACK_SIZE == buf.cap);
    testrun(!buf.heap);

    memset(&buf, 0, sizeof(buf));
    testrun(!ov_log_format_plain_text(&buf, OV_LOG_INFO, "f.c", "fn", 1, "x"));
    testrun(buf.data == buf.stack);
    testrun(0 == buf.len);

    memset(&buf, 0, sizeof(buf));
    testrun(!ov_log_format_entry(&buf, OV_LOG_TEXT, OV_LOG_INFO, "f.c", "fn", 1,
                                 "x"));
    testrun(buf.data == buf.stack);

    /* Storage without capacity: grows to the default size on the heap */
    memset(&buf, 0, sizeof(buf));
    buf.data = buf.stack;
    testrun(ov_log_buf_append(&buf, "abc", 3));
    testrun(buf.heap);
    testrun(buf.data != buf.stack);
    testrun(OV_LOG_LINE_STACK_SIZE == buf.cap);
    testrun(3 == buf.len);
    testrun(0 == strcmp("abc", buf.data));

    /* Exactly up to the capacity nothing is reallocated */
    char *data = buf.data;
    char fill[OV_LOG_LINE_STACK_SIZE];
    memset(fill, 'f', sizeof(fill));
    testrun(ov_log_buf_append(&buf, fill, OV_LOG_LINE_STACK_SIZE - 4));
    testrun(data == buf.data);
    testrun(OV_LOG_LINE_STACK_SIZE == buf.cap);
    testrun(OV_LOG_LINE_STACK_SIZE - 1 == buf.len);

    testrun(ov_log_buf_append_char(&buf, 'z'));
    testrun(2 * OV_LOG_LINE_STACK_SIZE == buf.cap);
    testrun('z' == buf.data[OV_LOG_LINE_STACK_SIZE - 1]);
    testrun('\0' == buf.data[OV_LOG_LINE_STACK_SIZE]);
    testrun('a' == buf.data[0]);

    ov_log_buf_clear(&buf);
    testrun(buf.data == buf.stack);

    /* Null guards of the formatters */
    testrun(!ov_log_format_json(&buf, OV_LOG_INFO, "f.c", NULL, 1, "x"));
    testrun(!ov_log_format_json(&buf, OV_LOG_INFO, "f.c", "fn", 1, NULL));
    testrun(0 == buf.len);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_truncate_utf8_safe(void) {

    testrun(0 == truncate_utf8_safe("abc", 0));
    testrun(3 == truncate_utf8_safe("abc", 3));
    testrun(2 == truncate_utf8_safe("abc", 2));

    /* Complete sequences are kept */
    testrun(3 == truncate_utf8_safe("a\xc3\xb6", 3));
    testrun(4 == truncate_utf8_safe("a\xe2\x82\xac", 4));
    testrun(5 == truncate_utf8_safe("a\xf0\x9f\x98\x80", 5));

    /* Cut within a sequence: The whole sequence is dropped */
    testrun(1 == truncate_utf8_safe("a\xc3\xb6", 2));
    testrun(1 == truncate_utf8_safe("a\xe2\x82\xac", 2));
    testrun(1 == truncate_utf8_safe("a\xe2\x82\xac", 3));
    testrun(1 == truncate_utf8_safe("a\xf0\x9f\x98\x80", 2));
    testrun(1 == truncate_utf8_safe("a\xf0\x9f\x98\x80", 3));
    testrun(1 == truncate_utf8_safe("a\xf0\x9f\x98\x80", 4));
    testrun(0 == truncate_utf8_safe("\xc3\xb6", 1));

    /* Nothing but continuation bytes: No start to cut at */
    testrun(2 == truncate_utf8_safe("\x80\x80", 2));

    /* Continuation bytes behind a plain character */
    testrun(3 == truncate_utf8_safe("a\x80\x80", 3));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_escaping(void) {

    ov_log_buf buf;
    ov_log_buf_init(&buf);

    /* JSON */
    testrun(append_json_string_content(&buf, ""));
    testrun(0 == buf.len);

    testrun(append_json_string_content(&buf, "plain"));
    testrun(0 == strcmp("plain", buf.data));
    ov_log_buf_reset(&buf);

    testrun(append_json_string_content(
        &buf, "\"q\" back\\slash\nnl\rcr\ttab \x01 \x1f \x7f end"));
    testrun(0 == strcmp("\\\"q\\\" back\\\\slash\\nnl\\rcr\\ttab \\u0001 "
                        "\\u001f \\u007f end",
                        buf.data));
    ov_log_buf_reset(&buf);

    /* Escapes at the very start and the very end, and in a row */
    testrun(append_json_string_content(&buf, "\n\n\"x\""));
    testrun(0 == strcmp("\\n\\n\\\"x\\\"", buf.data));
    ov_log_buf_reset(&buf);

    /* Valid UTF-8 is kept, invalid bytes become U+FFFD */
    testrun(append_json_string_content(
        &buf, "\xc3\xb6 \xe2\x82\xac \xf0\x9f\x98\x80 \xff \xc3 \xed\xa0\x80"));
    testrun(0 == strcmp("\xc3\xb6 \xe2\x82\xac \xf0\x9f\x98\x80 \\ufffd "
                        "\\ufffd \\ufffd\\ufffd\\ufffd",
                        buf.data));
    ov_log_buf_reset(&buf);

    /* Nowhere to append to */
    ov_log_buf none;
    memset(&none, 0, sizeof(none));
    testrun(!append_json_string_content(&none, "plain"));
    testrun(!append_json_string_content(&none, "\n"));
    testrun(!append_json_string_content(&none, "plain\n"));
    testrun(append_json_string_content(&none, ""));

    /* Plain text */
    testrun(append_text_content(&buf, ""));
    testrun(0 == buf.len);

    testrun(append_text_content(&buf, "a\tb\nc\rd\x1b[31m\x7f"));
    testrun(0 == strcmp("a\tb\n\tc\\x0Dd\\x1B[31m\\x7F", buf.data));
    ov_log_buf_reset(&buf);

    testrun(append_text_content(&buf, "\nstart"));
    testrun(0 == strcmp("\n\tstart", buf.data));
    ov_log_buf_reset(&buf);

    /* Only C1 controls (U+0080 - U+009F) are escaped, their neighbours
     * are not, a byte which is no UTF-8 is */
    testrun(append_text_content(&buf, "\xc2\x80|\xc2\x9f|\xc2\xa0|\xc2\x7e"));
    testrun(0 ==
            strcmp("\\xC2\\x80|\\xC2\\x9F|\xc2\xa0|\\xC2\x7e", buf.data));
    ov_log_buf_reset(&buf);

    testrun(!append_text_content(&none, "plain"));
    testrun(!append_text_content(&none, "\n"));
    testrun(!append_text_content(&none, "plain\n"));
    testrun(append_text_content(&none, ""));

    ov_log_buf_clear(&buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* YYYY-MM-DDThh:mm:ss.nnnnnnnnnZ */
static bool is_timestamp(char const *str) {

    char const *pattern = "dddd-dd-ddTdd:dd:dd.dddddddddZ";

    for (size_t i = 0; 0 != pattern[i]; ++i) {

        if ('d' == pattern[i]) {
            if (('0' > str[i]) || ('9' < str[i])) {
                return false;
            }
        } else if (pattern[i] != str[i]) {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static int test_entry_layout(void) {

    ov_log_buf buf;
    ov_log_buf_init(&buf);

    testrun(!is_timestamp("2026-12-11 04:28:13.123456789Z"));
    testrun(is_timestamp("2026-12-11T04:28:13.123456789Z"));

    ov_log_buf_append_str(&buf, "is overwritten");

    testrun(ov_log_format_entry(&buf, OV_LOG_TEXT, OV_LOG_ERR, "file.c",
                                "func", 42, "line 1\nline 2"));

    testrun(is_timestamp(buf.data));
    testrun(0 ==
            strcmp(" [error] - file.c:42 (func): line 1\n\tline 2\n",
                   buf.data + 30));
    testrun(30 + 44 == buf.len);

    testrun(ov_log_format_entry(&buf, OV_LOG_JSON, OV_LOG_INFO, "fi\"le.c",
                                "fu\\nc", 7, "say \"hi\"\n"));

    char const *prefix = "\n{\n \"PRIO\" : 6,\n \"TIME\" : \"";
    testrun(0 == strncmp(prefix, buf.data, strlen(prefix)));
    testrun(is_timestamp(buf.data + strlen(prefix)));
    testrun(0 == strcmp("\",\n \"FILE\" : \"fi\\\"le.c\",\n \"FUNC\" : "
                        "\"fu\\\\nc\",\n \"LINE\" : 7,\n \"INFO\" : \"say "
                        "\\\"hi\\\"\\n\"\n}\n",
                        buf.data + strlen(prefix) + 30));

    ov_log_buf_clear(&buf);

    /* Only CR / LF at the end of a message are stripped */
    ov_log_text_buf tb = {0};
    testrun(helper_vtext(&tb, "\r\n"));
    testrun(0 == tb.len);
    testrun(0 == strcmp("", tb.data));
    testrun(helper_vtext(&tb, "a\nb \n"));
    testrun(4 == tb.len);
    testrun(0 == strcmp("a\nb ", tb.data));
    ov_log_text_buf_clear(&tb);
    testrun(NULL == tb.data);
    testrun(0 == tb.len);

    /* Too long: cut at the maximum, marked - line feeds are kept there */
    char *big = malloc(OV_LOG_MESSAGE_MAX_CHARS + 100);
    testrun(NULL != big);
    memset(big, 'x', OV_LOG_MESSAGE_MAX_CHARS + 99);
    big[OV_LOG_MESSAGE_MAX_CHARS + 99] = '\0';
    testrun(helper_vtext(&tb, "%s", big));
    testrun(tb.heap);
    testrun(OV_LOG_MESSAGE_MAX_CHARS + strlen(OV_LOG_TRUNCATED_MARK) == tb.len);
    testrun(tb.len == strlen(tb.data));
    testrun(0 == strcmp(OV_LOG_TRUNCATED_MARK,
                        tb.data + OV_LOG_MESSAGE_MAX_CHARS));
    testrun(0 == memcmp(big, tb.data, OV_LOG_MESSAGE_MAX_CHARS));
    ov_log_text_buf_clear(&tb);
    testrun(!tb.heap);

    /* Exactly the maximum is not truncated */
    big[OV_LOG_MESSAGE_MAX_CHARS] = '\0';
    testrun(helper_vtext(&tb, "%s", big));
    testrun(OV_LOG_MESSAGE_MAX_CHARS == tb.len);
    testrun(0 == strcmp(big, tb.data));
    ov_log_text_buf_clear(&tb);

    /* Exactly the stack size spills to the heap, one less does not */
    big[OV_LOG_TEXT_STACK_SIZE] = '\0';
    testrun(helper_vtext(&tb, "%s", big));
    testrun(tb.heap);
    testrun(OV_LOG_TEXT_STACK_SIZE == tb.len);
    ov_log_text_buf_clear(&tb);

    big[OV_LOG_TEXT_STACK_SIZE - 1] = '\0';
    testrun(helper_vtext(&tb, "%s", big));
    testrun(!tb.heap);
    testrun(OV_LOG_TEXT_STACK_SIZE - 1 == tb.len);
    ov_log_text_buf_clear(&tb);

    free(big);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_log_format", test_ov_log_buf, test_ov_log_utf8_sequence_length,
          test_ov_log_format_vtext, test_ov_log_format_plain_and_json,
          test_ov_log_buf_uninitialized, test_truncate_utf8_safe, test_escaping,
          test_entry_layout);
