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
        @file           ov_sdp_validate_test.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        ------------------------------------------------------------------------
*/
#include <string.h>

/* The comparisons of ov_sdp_validate, counted */
static size_t g_memcmp_calls = 0;

static int test_memcmp(const void *a, const void *b, size_t length) {

    g_memcmp_calls++;
    return memcmp(a, b, length);
}

#include "ov_sdp_internal.h"
#define memcmp test_memcmp
#include "ov_sdp_validate.c"
#undef memcmp
static bool validate_attributes(const char *line, size_t length, char **next) {
    return validate_attributes_bounded(line, length, next, NULL);
}
static bool validate_media_descriptions(const char *line, size_t length,
                                        char **next) {
    return validate_media_descriptions_bounded(line, length, next, NULL);
}
#include <ov_test/testrun.h>
#include "../include/ov_sdp_attribute.h"

int test_ov_sdp_validate(void) {

    char *string = "v=0\r\n"
                   "o=u 1 2 n a x\r\n"
                   "s=n\r\n"
                   "t=0 0\r\n";

    size_t len = strlen(string);

    testrun(!ov_sdp_validate(NULL, 0));
    testrun(!ov_sdp_validate(string, 0));
    testrun(!ov_sdp_validate(NULL, len));

    testrun(ov_sdp_validate(string, len));
    testrun(!ov_sdp_validate(string, len - 1));

    // check with attributes
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "t=0 0\r\n"
             "a=whatever:1 1\r\n"
             "a=key:value\r\n"
             "a=key:some value\r\n"
             "a=fmtp:1 1\r\n"
             "a=fmtp:2 2\r\n"
             "a=fmtp:valid true\r\n"
             "a=something\r\n";

    testrun(ov_sdp_validate(string, strlen(string)));

    // check with attributes in media descriptions
    string = "v=0\r\n"
             "o=u 1 2 n a x\r\n"
             "s=n\r\n"
             "c=1 2 3\r\n"
             "t=0 0\r\n"
             "a=whatever:1 1\r\n"
             "a=key:value\r\n"
             "a=key:some value\r\n"
             "a=fmtp:1 1\r\n"
             "a=fmtp:2 2\r\n"
             "a=fmtp:valid true\r\n"
             "a=something\r\n"

             "m=1 2 3 4 5\r\n"
             "a=what:1 1\r\n"
             "a=k:value\r\n"
             "a=k:some value\r\n"
             "a=fmtp:x 1\r\n"
             "a=fmtp:y 2\r\n"
             "a=fmtp:z 3\r\n"
             "a=something\r\n"

             "m=1 2 3 4 5\r\n"

             "m=1 2 3 4 5\r\n"
             "a=what:1 1\r\n"
             "a=k:value\r\n"
             "a=k:some value\r\n"
             "a=fmtp:1 1\r\n"
             "a=fmtp:2 2\r\n"
             "a=fmtp:3 3\r\n"
             "a=something\r\n";

    testrun(ov_sdp_validate(string, strlen(string)));

    // check all
    string = "v=0\r\n"
             "o=user 1 2 n a x\r\n"
             "s=name\r\n"
             "i=info\r\n"
             "u=s:p\r\n"
             "e=1@1\r\n"
             "e=2@2\r\n"
             "e=3@3\r\n"
             "p=1234\r\n"
             "p=1235\r\n"
             "c=1 2 3\r\n"
             "b=1:2\r\n"
             "b=2:2\r\n"
             "b=3:2\r\n"
             "t=0 0\r\n"
             "r=0 0 0\r\n"
             "r=1h 1d 1m\r\n"
             "t=0 0\r\n"
             "t=0 0\r\n"
             "z=3034423619 2\r\n"
             "k=clear:text\r\n"
             "a=key1:value\r\n"
             "a=key2:value\r\n"
             "a=key3:value\r\n"
             "a=key4\r\n"
             "m=1 2 3 4\r\n"
             "m=1 1 1/2 1\r\n"
             "m=audio 1 RTP/AVP 99\r\n"
             "i=info\r\n"
             "c=1 2 3\r\n"
             "m=audio 1 RTP/AVP 99\r\n"
             "b=2:1\r\n"
             "m=audio 1 RTP/AVP 99\r\n"
             "i=info\r\n"
             "c=1 2 3\r\n"
             "c=2 2 3\r\n"
             "c=3 2 3\r\n"
             "b=1:1\r\n"
             "b=2:1\r\n"
             "b=3:1\r\n"
             "b=4:1\r\n"
             "k=clear:text\r\n"
             "a=key1\r\n"
             "a=key2\r\n";

    len = strlen(string);
    testrun(ov_sdp_validate(string, len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_time(void) {

    char *string = NULL;
    char *next = NULL;
    size_t len = 0;

    string = "t=0 0\r\n"
             "r=0 0 0\r\n"
             "r=1h 1d 1m\r\n"
             "t=0 0\r\n"
             "t=0 0\r\n"
             "z=3034423619 2\r\n"
             "k=clear:text\r\n";

    len = strlen(string);

    testrun(validate_time(string, len, &next));
    testrun(next[0] == 'k');

    // check all
    string = "t=0 0\r\n"
             "r=1h 1d 1m\r\n"
             "t=0 0\r\n"
             "r=0 0 0\r\n"
             "r=1h 1d 1m\r\n"
             "t=0 0\r\n"
             "r=0 0 0\r\n"
             "r=1h 1d 1m\r\n"
             "t=0 0\r\n"
             "t=0 0\r\n"
             "t=0 0\r\n"
             "z=3034423619 2d 3034423620 -3s 3034423621 5h 3034423622 7\r\n"
             "k=clear:text\r\n";

    len = strlen(string);
    testrun(validate_time(string, len, &next));
    testrun(next[0] == 'k');

    // z= ends the time fields (RFC 8866 5), a following t= is not consumed
    string = "t=0 0\r\n"
             "z=3034423619 2\r\n"
             "t=0 0\r\n"
             "k=clear:text\r\n";

    len = strlen(string);
    testrun(validate_time(string, len, &next));
    testrun(next[0] == 't');

    string = "t=0 1\r\n";
    len = strlen(string);
    testrun(!validate_time(string, len, &next));

    string = "t=0 123456789\r\n";
    len = strlen(string);
    testrun(!validate_time(string, len, &next));

    string = "t=0 1234567890\r\n";
    len = strlen(string);
    testrun(validate_time(string, len, &next));

    string = "t=1 1234567890\r\n";
    len = strlen(string);
    testrun(!validate_time(string, len, &next));

    string = "t=123456789 1234567890\r\n";
    len = strlen(string);
    testrun(!validate_time(string, len, &next));

    string = "t=1234567890 1234567890\r\n";
    len = strlen(string);
    testrun(validate_time(string, len, &next));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_attribute(void) {

    char *string = NULL;
    char *next = NULL;
    size_t len = 0;

    string = "a=test\r\nx";
    len = strlen(string);
    testrun(validate_attributes(string, len, &next));
    testrun(*next == 'x');

    string = "a=key:value\r\nx";
    len = strlen(string);
    testrun(validate_attributes(string, len, &next));
    testrun(*next == 'x');

    string = "a=key:1\r\na=key:2\r\na=x\r\na=z:v\r\nx";
    len = strlen(string);
    testrun(validate_attributes(string, len, &next));
    testrun(*next == 'x');

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_number(void) {

    char *str = "1";
    size_t len = strlen(str);
    uint64_t nbr = 0;

    testrun(!ov_sdp_parse_number(NULL, 0, NULL));
    testrun(!ov_sdp_parse_number(NULL, len, &nbr));
    testrun(!ov_sdp_parse_number(str, 0, &nbr));
    testrun(!ov_sdp_parse_number(str, len, NULL));

    testrun(ov_sdp_parse_number(str, len, &nbr));
    testrun(nbr == 1);

    str = "1234abc";
    len = strlen(str);
    testrun(ov_sdp_parse_number(str, 1, &nbr));
    testrun(nbr == 1);
    testrun(ov_sdp_parse_number(str, 2, &nbr));
    testrun(nbr == 12);
    testrun(ov_sdp_parse_number(str, 3, &nbr));
    testrun(nbr == 123);
    testrun(ov_sdp_parse_number(str, 4, &nbr));
    testrun(nbr == 1234);
    testrun(!ov_sdp_parse_number(str, 5, &nbr));
    testrun(nbr == 0);
    testrun(!ov_sdp_parse_number(str, len, &nbr));
    testrun(nbr == 0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_media_descriptions(void) {

    char *string = NULL;
    char *next = NULL;
    size_t len = 0;

    string = "m=1 2 3 4\r\nx";
    len = strlen(string);
    testrun(validate_media(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5\r\nx";
    len = strlen(string);
    testrun(validate_media(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2 1/2 1\r\nx";
    len = strlen(string);
    testrun(validate_media(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\ni=1\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\nc=a b c\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\nb=0:0\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\nb=0:0\r\nb=1:1\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\nk=prompt\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\na=test\r\na=x:y\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    string = "m=1 2/3 4 5 6 7 8 9\r\n"
             "i=1\r\n"
             "c=a b c\r\n"
             "b=0:0\r\n"
             "k=clear:text\r\n"
             "a=test\r\na=x:y\r\nx";
    len = strlen(string);
    testrun(validate_media_descriptions(string, len, &next));
    testrun(*next == 'x');

    return testrun_log_success();
}

static bool sdp_check_exact(const char *sdp, bool expect_valid) {

    /* Copy into a buffer of exactly strlen(sdp) bytes without terminator,
     * so any read beyond the input is caught by ASan */

    size_t len = strlen(sdp);
    char *buffer = malloc(len);
    if (!buffer)
        return false;

    memcpy(buffer, sdp, len);

    bool valid = ov_sdp_validate(buffer, len);
    ov_sdp_session *session = ov_sdp_parse(buffer, len);
    bool parsed = (NULL != session);
    session = ov_sdp_session_free(session);

    free(buffer);

    if (valid != expect_valid) {
        testrun_log_error("validate %s: %s", valid ? "accepted" : "rejected",
                          sdp);
        return false;
    }

    if (parsed != expect_valid) {
        testrun_log_error("parse %s: %s", parsed ? "accepted" : "rejected",
                          sdp);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_repeat_line_bounds(void) {

    const char *head = "v=0\r\n"
                       "o=- 1 1 IN IP4 1.2.3.4\r\n"
                       "s=x\r\n"
                       "t=0 0\r\n";

    const char *invalid[] = {
        "r=1\r\n",          // used to SEGV (memchr with wrapped length)
        "r=\r\n",           //
        "r=1 \r\n",         //
        "r=1 1d\r\n",       // offset missing
        "r=1 1d \r\n",      //
        "r=1 1d 1\r\nr=1\r\n",
        // a= after r= is not covered: attribute and media sections have
        // their own unchecked length arithmetic (separate fix)
    };

    const char *valid[] = {
        "r=1 1d 1\r\n",
        "r=12345678 1d 1h 1m 1s\r\n",
        "r=1 1d 1\r\nr=0 0 0\r\n",
        "z=2882844526 1d\r\n",
        "r=1 1d 1\r\nz=2882844526 1d 2898848070 2d\r\n",
    };

    char sdp[512] = {0};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, invalid[i]);
        testrun(sdp_check_exact(sdp, false));
    }

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, valid[i]);
        testrun(sdp_check_exact(sdp, true));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_zone_negative_offsets(void) {

    /* RFC 8866 5.11: z=<adjustment time> <offset> ..., the offset MAY be
     * negative. ov_sdp_validate used to reject what parse accepts. */

    const char *head = "v=0\r\n"
                       "o=- 1 1 IN IP4 1.2.3.4\r\n"
                       "s=x\r\n"
                       "t=2873397496 2873404696\r\n";

    const char *valid[] = {
        "z=2882844526 -1h 2898848070 0\r\n", // RFC 8866 example
        "z=2882844526 -1d\r\n",
        "z=2882844526 -25s\r\n",
        "z=2882844526 -1 2898848070 2d 2900000000 -3h\r\n",
        "r=604800 3600 0 90000\r\nz=2882844526 -1h\r\n",
        "z=2882844526 -1h\r\na=x\r\n",
        "t=2873404697 2873404698\r\nz=2882844526 -1h\r\n", // after last t=
    };

    const char *invalid[] = {
        "z=-2882844526 1h\r\n", // the adjustment time is never negative
        "z=2882844526 --1h\r\n", //
        "z=2882844526 -\r\n",    //
        "z=2882844526 -h\r\n",   //
        "z=2882844526 1h -2898848070 2h\r\n",
        "z=2882844526 +1h\r\n",
        // adjustment time = POS-DIGIT 9*DIGIT (RFC 8866 9)
        "z=1 -1h\r\n",
        "z=0 -25s\r\n",
        "z=288284452 -1h\r\n",  // 9 digits
        "z=0882844526 -1h\r\n", // leading zero
        "z=2882844526s -1h\r\n",
        // z= follows the last t= block only (RFC 8866 5)
        "z=2882844526 -1h\r\nt=2873404697 2873404698\r\n",
        "z=2882844526 -1h\r\nz=2898848070 0\r\n",
    };

    char sdp[512] = {0};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, valid[i]);
        testrun(sdp_check_exact(sdp, true));
    }

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, invalid[i]);
        testrun(sdp_check_exact(sdp, false));
    }

    // parse -> stringify -> validate keeps the negative offsets
    snprintf(sdp, sizeof(sdp), "%s%s", head, valid[0]);
    ov_sdp_session *session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);

    char *out = ov_sdp_stringify(session, false);
    testrun(out);
    testrun(NULL != strstr(out, "z=2882844526 -1h 2898848070 0\r\n"));
    testrun(ov_sdp_validate(out, strlen(out)));

    free(out);
    session = ov_sdp_session_free(session);

    /* every t= block keeps its own r= lines, all z= pairs stay in one line
     * (each pair used to be written as a line of its own, every block got
     * the entries of the first one, and the last value of a block ran on
     * into the next t= line) */
    const char *blocks = "v=0\r\n"
                         "o=- 1 1 IN IP4 1.2.3.4\r\n"
                         "s=x\r\n"
                         "t=3034423619 3042462419\r\n"
                         "r=7d 1h 0 25h\r\n"
                         "r=1d 2h 0\r\n"
                         "t=3042462420 3050000000\r\n"
                         "r=1d 2h 0 3h\r\n"
                         "z=2882844526 -1h 2898848070 0 2900000000 1d\r\n";

    session = ov_sdp_parse(blocks, strlen(blocks));
    testrun(session);
    out = ov_sdp_stringify(session, false);
    testrun(out);
    testrun(0 == strcmp(out, blocks));
    testrun(ov_sdp_validate(out, strlen(out)));
    free(out);
    session = ov_sdp_session_free(session);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_trailing_content(void) {

    /* A line nothing in the grammar accepts MUST fail the whole SDP.
     * Validate accepted one such line after the time fields, parse ignored
     * it and everything after it, so z= placement could not be enforced. */

    const char *head = "v=0\r\n"
                       "o=- 1 1 IN IP4 1.2.3.4\r\n"
                       "s=x\r\n"
                       "t=0 0\r\n";

    const char *invalid[] = {
        "x=junk\r\n",
        "a=x\r\nt=0 0\r\n",
        "k=prompt\r\nv=0\r\n",
        "m=audio 1 RTP/AVP 0\r\nt=0 0\r\n",
        "m=audio 1 RTP/AVP 0\r\na=x\r\nx=junk\r\n",
        "z=2882844526 -1h\r\nt=0 0\r\n",
    };

    char sdp[512] = {0};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, invalid[i]);
        testrun(sdp_check_exact(sdp, false));
    }

    // a terminating zero is content too
    snprintf(sdp, sizeof(sdp), "%s", head);
    testrun(ov_sdp_validate(sdp, strlen(sdp)));
    testrun(!ov_sdp_validate(sdp, strlen(sdp) + 1));
    ov_sdp_session *session = ov_sdp_parse(sdp, strlen(sdp) + 1);
    testrun(NULL == session);

    // parse ends after the attributes of the last media description
    snprintf(sdp, sizeof(sdp), "%sm=audio 1 RTP/AVP 0\r\na=x\r\na=y:z\r\n",
             head);
    session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);
    testrun(session->description);
    testrun(session->description->attributes);
    session = ov_sdp_session_free(session);

    // JSON string input, length used to include the terminating zero
    ov_value *val = ov_value_string("v=0\\r\\n"
                                        "o=- 1 1 IN IP4 1.2.3.4\\r\\n"
                                        "s=x\\r\\n"
                                        "t=0 0\\r\\n");
    session = ov_sdp_session_from_value(val);
    testrun(session);
    session = ov_sdp_session_free(session);
    val = ov_value_free(val);

    return testrun_log_success();
}

/* The types of the b= lines are compared with some, not with all others: an
 * SDP of 1 MB took about a second */
int check_many_bandwidth_types(void) {

    const size_t lines = OV_SDP_MAX_LIST_ITEMS;
    const size_t size = 64 * lines;
    char *sdp = calloc(1, size);
    testrun(sdp);

    /* repeated: the type of which line is the one of the first again,
     * 0 for none */
    const size_t repeated[] = {0, 1, lines / 2, lines - 1};

    for (size_t i = 0; i < sizeof(repeated) / sizeof(repeated[0]); i++) {

        size_t used = (size_t)snprintf(
            sdp, size,
            "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
            "m=audio 9 RTP/AVP 0\r\n");

        for (size_t k = 0; k < lines; k++) {

            // all of one length, in no order
            size_t type = (0 != repeated[i]) && (k == repeated[i]) ? 0 : k;
            used += (size_t)snprintf(sdp + used, size - used, "b=%04zx:1\r\n",
                                     0x1000 + ((type * 389) % lines));
        }

        testrun(used < size);

        g_memcmp_calls = 0;
        bool valid = ov_sdp_validate(sdp, used);
        testrun(valid == (0 == repeated[i]));

        // n log2(n), with something to spare; n * n / 2 is 512 * n
        testrun(g_memcmp_calls < 40 * lines);

        ov_sdp_session *session = ov_sdp_parse(sdp, used);
        testrun(valid == (NULL != session));
        session = ov_sdp_session_free(session);
    }

    // one line more than a list may have
    size_t used = (size_t)snprintf(
        sdp, size, "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
                   "m=audio 9 RTP/AVP 0\r\n");
    for (size_t k = 0; k <= lines; k++)
        used += (size_t)snprintf(sdp + used, size - used, "b=%zx:1\r\n", k);
    testrun(!ov_sdp_validate(sdp, used));
    testrun(NULL == ov_sdp_parse(sdp, used));

    // types which are the start of another, or differ in case
    const char *some = "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\n"
                       "b=A:1\r\nb=AB:1\r\nb=a:1\r\nb=ab:1\r\nb=ABC:1\r\n"
                       "t=0 0\r\n";
    testrun(ov_sdp_validate(some, strlen(some)));
    ov_sdp_session *session = ov_sdp_parse(some, strlen(some));
    testrun(session);
    session = ov_sdp_session_free(session);

    free(sdp);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_repeated_bandwidth(void) {

    /* parse keeps one value per bandwidth type, validate and parse refuse
     * a second b= of a type alike, in the session and in a media */

    const char *head = "v=0\r\n"
                       "o=- 1 1 IN IP4 1.2.3.4\r\n"
                       "s=x\r\n";

    const char *media = "t=0 0\r\n"
                        "m=audio 1 RTP/AVP 0\r\n";

    const char *valid[] = {"b=AS:1\r\n", "b=AS:1\r\nb=CT:2\r\n",
                           "b=AS:1\r\nb=ASX:2\r\nb=A:3\r\n"};

    const char *invalid[] = {"b=AS:1\r\nb=AS:2\r\n",
                             "b=AS:1\r\nb=AS:1\r\n",
                             "b=AS:1\r\nb=CT:2\r\nb=AS:3\r\n",
                             "b=AS:1\r\nb=CT:2\r\nb=CT:3\r\n"};

    char sdp[512] = {0};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s%s", head, valid[i], media);
        testrun(sdp_check_exact(sdp, true));

        snprintf(sdp, sizeof(sdp), "%s%s%s", head, media, valid[i]);
        testrun(sdp_check_exact(sdp, true));
    }

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s%s", head, invalid[i], media);
        testrun(sdp_check_exact(sdp, false));

        snprintf(sdp, sizeof(sdp), "%s%s%s", head, media, invalid[i]);
        testrun(sdp_check_exact(sdp, false));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdp_section_bounds(void) {

    /* SDPs ending in every optional section, checked with validate and
     * parse on exactly sized buffers, see sdp_check_exact */

    const char *head = "v=0\r\n"
                       "o=- 1 1 IN IP4 1.2.3.4\r\n"
                       "s=x\r\n"
                       "t=0 0\r\n";

    const char *valid[] = {
        "a=x\r\n",
        "a=x\r\na=y:z\r\n",
        "k=prompt\r\n",
        "k=prompt\r\na=x\r\n",
        "m=audio 1 RTP/AVP 0\r\n",
        "m=audio 1 RTP/AVP 0\r\ni=x\r\n",
        "m=audio 1 RTP/AVP 0\r\nc=IN IP4 1.2.3.4\r\n",
        "m=audio 1 RTP/AVP 0\r\nb=AS:64\r\n",
        "m=audio 1 RTP/AVP 0\r\nk=prompt\r\n",
        "m=audio 1 RTP/AVP 0\r\na=rtpmap:0 PCMU/8000\r\n",
        "a=x\r\nm=audio 1 RTP/AVP 0\r\na=y\r\nm=video 2 RTP/AVP 31\r\n",
    };

    const char *invalid[] = {
        "a=x",                         // last line without CRLF
        "a=x\r",                       //
        "a=x\r\na",                    //
        "k=prompt",                    //
        "m=audio 1 RTP/AVP 0",         //
        "m=audio 1 RTP/AVP 0\r\na=x",  //
        "m=audio 1 RTP/AVP 0\r\nc=IN", //
    };

    char sdp[512] = {0};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, valid[i]);
        testrun(sdp_check_exact(sdp, true));
    }

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        snprintf(sdp, sizeof(sdp), "%s%s", head, invalid[i]);

        /* ov_sdp_parse stops at the first line it cannot read after the
         * time fields and ignores the remainder, so truncated input is
         * only rejected by ov_sdp_validate. Parsing must stay within the
         * input (ASan) and must not crash. */

        size_t len = strlen(sdp);
        char *buffer = malloc(len);
        testrun(buffer);
        memcpy(buffer, sdp, len);

        testrun(!ov_sdp_validate(buffer, len));
        ov_sdp_session *session = ov_sdp_parse(buffer, len);
        session = ov_sdp_session_free(session);

        free(buffer);
    }

    // lists before the time fields, used to get the full input size
    const char *lists[] = {
        "v=0\r\no=- 1 1 IN IP4 1.2.3.4\r\ns=x\r\n"
        "e=a@b.c\r\ne=d@e.f\r\nt=0 0\r\n",
        "v=0\r\no=- 1 1 IN IP4 1.2.3.4\r\ns=x\r\n"
        "p=+1 617 555 6011\r\nt=0 0\r\n",
        "v=0\r\no=- 1 1 IN IP4 1.2.3.4\r\ns=x\r\n"
        "b=AS:64\r\nb=CT:128\r\nt=0 0\r\n",
    };

    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++) {
        testrun(sdp_check_exact(lists[i], true));
    }

    return testrun_log_success();
}

int check_email_brackets(void) {

    /* e=A <> crashed validate and parse: the length of the address wrapped
     * around and memory far beyond the buffer was searched. */

    struct {
        const char *email;
        bool valid;
    } data[] = {{"A <>", false},
                {"A <a@b>", true},
                {"a@b ()", false},
                {"a@b (x)", true}};

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        char in[200] = {0};
        int len = snprintf(in, sizeof(in),
                           "v=0\r\n"
                           "o=- 1 2 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "e=%s\r\n"
                           "t=0 0\r\n",
                           data[i].email);

        char *exact = malloc(len);
        testrun(exact);
        memcpy(exact, in, len);

        testrun(data[i].valid == ov_sdp_validate(exact, len));

        ov_sdp_session *session = ov_sdp_parse(exact, len);
        testrun(data[i].valid == (NULL != session));

        if (session) {
            char *out = ov_sdp_stringify(session, false);
            testrun(out);
            testrun(0 == strcmp(out, in));
            free(out);
        }

        free(exact);
        ov_sdp_session_free(session);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define CHECK_SDP_HEAD                                                         \
    "v=0\r\n"                                                                  \
    "o=- 1 2 IN IP4 127.0.0.1\r\n"                                             \
    "s=-\r\n"                                                                  \
    "t=0 0\r\n"


int check_validate_exact_buffers(void) {

    /* The lines of origin and connection were searched with the length of
     * the whole line again after the position had moved on, and a line
     * feed as first byte was checked for the byte in front of the buffer.
     * Buffers of the exact size, without terminator: reads behind them are
     * reported by AddressSanitizer. */

    const char *data[] = {
        "\n=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "v=0\r\no=aaaaaaaaaaaaaaaaaaaaaaaaaa 1\r\n",
        "v=0\r\no=aaaaaaaaaaaaaaaaaaaaaaaaaa 1 2\r\n",
        CHECK_SDP_HEAD "m=audio 1 RTP/AVP 0\r\nc=IN IP4\r\n",
        CHECK_SDP_HEAD "m=audio 1 RTP/AVP 0\r\nc=IN\r\n",
        "v=0\r\no=- 1 2 IN IP4\r\n"};

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        size_t len = strlen(data[i]);
        char *exact = malloc(len);
        testrun(exact);
        memcpy(exact, data[i], len);

        testrun(!ov_sdp_validate(exact, len));

        ov_sdp_session *session = ov_sdp_parse(exact, len);
        testrun(NULL == session);

        free(exact);
    }

    return testrun_log_success();
}

int check_long_numbers(void) {

    /* Numbers were copied to an array on the stack of the size of the
     * input: 16 MiB of digits in o= passed validate and overflowed the
     * stack in parse. */

    const size_t digits = 16 * 1024 * 1024;
    const char *head = "v=0\r\no=- ";
    const char *tail = " 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n";

    size_t size = strlen(head) + digits + strlen(tail);
    char *buffer = malloc(size);
    testrun(buffer);

    memcpy(buffer, head, strlen(head));
    memset(buffer + strlen(head), '1', digits);
    memcpy(buffer + strlen(head) + digits, tail, strlen(tail));

    testrun(NULL == ov_sdp_parse(buffer, size));

    // leading zeros
    memset(buffer + strlen(head), '0', digits);
    testrun(NULL == ov_sdp_parse(buffer, size));
    free(buffer);

    const char *valid = "v=0\r\no=- 00000000000000000000000000000000000001 2 "
                        "IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n";

    ov_sdp_session *session = ov_sdp_parse(valid, strlen(valid));
    testrun(session);
    testrun(1 == session->origin.id);
    testrun(2 == session->origin.version);
    testrun(NULL == ov_sdp_session_free(session));

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

#define LINE_SIZE(x) x, strlen(x)

int check_line_frame(void) {

    char *next = NULL;
    char *inner = NULL;
    char *outer = NULL;

    const char *line = "x=abc\r\ny=d";

    // intro and line end
    testrun(parse_line_frame(line, strlen(line), &next, &inner, &outer, true,
                             true, 'x'));
    testrun(next == line + 2);
    testrun(inner == line + 4);
    testrun(outer == line + 7);

    testrun(!parse_line_frame(NULL, 10, &next, &inner, &outer, true, true, 'x'));
    testrun(!parse_line_frame(line, 10, &next, NULL, &outer, true, true, 'x'));
    testrun(!parse_line_frame(line, 3, &next, &inner, &outer, true, true, 'x'));
    testrun(!parse_line_frame(line, 10, &next, &inner, &outer, true, true, 'y'));
    testrun(
        !parse_line_frame("x:abc\r\n", 7, &next, &inner, &outer, true, true, 'x'));
    // no line end within size
    testrun(!parse_line_frame(line, 6, &next, &inner, &outer, true, true, 'x'));
    testrun(
        !parse_line_frame("x=abc\n\r", 7, &next, &inner, &outer, true, true, 'x'));

    // next and outer are optional
    inner = NULL;
    testrun(parse_line_frame(line, strlen(line), NULL, &inner, NULL, true, true,
                             'x'));
    testrun(inner == line + 4);

    // intro only: the content is what is left of the size
    next = inner = outer = NULL;
    testrun(parse_line_frame(line, 5, &next, &inner, &outer, true, false, 'x'));
    testrun(next == line + 2);
    testrun(inner == line + 4);
    testrun(outer == line + 5);

    testrun(!parse_line_frame(line, 1, &next, &inner, &outer, true, false, 'x'));
    testrun(!parse_line_frame(line, 5, &next, &inner, &outer, true, false, 'a'));
    testrun(
        !parse_line_frame("x abc", 5, &next, &inner, &outer, true, false, 'x'));

    inner = NULL;
    testrun(parse_line_frame(line, 5, NULL, &inner, NULL, true, false, 'x'));
    testrun(inner == line + 4);

    // line end only
    line = "ab\r\ncd";
    next = inner = outer = NULL;
    testrun(parse_line_frame(line, strlen(line), &next, &inner, &outer, false,
                             true, 0));
    testrun(next == line);
    testrun(inner == line + 1);
    testrun(outer == line + 4);

    inner = NULL;
    testrun(
        parse_line_frame(line, strlen(line), NULL, &inner, NULL, false, true, 0));
    testrun(inner == line + 1);

    testrun(!parse_line_frame(line, 1, &next, &inner, &outer, false, true, 0));
    testrun(!parse_line_frame(line, 3, &next, &inner, &outer, false, true, 0));
    testrun(!parse_line_frame("\nabcd", 5, &next, &inner, &outer, false, true, 0));
    testrun(!parse_line_frame("a\nbcd", 5, &next, &inner, &outer, false, true, 0));
    testrun(!parse_line_frame("ab\ncd", 5, &next, &inner, &outer, false, true, 0));

    // neither intro nor line end
    next = inner = outer = NULL;
    testrun(parse_line_frame(line, 2, &next, &inner, &outer, false, false, 0));
    testrun(next == line);
    testrun(inner == line + 1);
    testrun(outer == line + 2);

    inner = NULL;
    testrun(parse_line_frame(line, 2, NULL, &inner, NULL, false, false, 0));
    testrun(inner == line + 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_media_port(void) {

    uint16_t port = 1;
    uint16_t ports = 1;

    testrun(ov_sdp_parse_media_port(LINE_SIZE("5000"), &port, &ports));
    testrun(5000 == port);
    testrun(0 == ports);

    testrun(ov_sdp_parse_media_port(LINE_SIZE("5000/2"), &port, &ports));
    testrun(5000 == port);
    testrun(2 == ports);

    testrun(ov_sdp_parse_media_port(LINE_SIZE("0"), &port, &ports));
    testrun(0 == port);
    testrun(0 == ports);

    testrun(ov_sdp_parse_media_port(LINE_SIZE("65535/65535"), &port, &ports));
    testrun(65535 == port);
    testrun(65535 == ports);

    // only the length given is used
    testrun(ov_sdp_parse_media_port("5000/23", 6, &port, &ports));
    testrun(5000 == port);
    testrun(2 == ports);
    testrun(ov_sdp_parse_media_port("5000/23", 3, &port, &ports));
    testrun(500 == port);
    testrun(0 == ports);

    const char *invalid[] = {
        "",        "/",          "/2",      "5000/",      "65536",
        "99999",   "123456",     "-1",      "+5",         " 5",
        "5 ",      "5a",         "0x10",    "5000/0",     "5000/02",
        "5000/-1", "5000/65536", "5000/a",  "5000/123456", "5000/2/3",
        "5000/ 2", "50.0",       "5000//2", "a/2"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        port = 1;
        ports = 1;
        testrun(
            !ov_sdp_parse_media_port(LINE_SIZE(invalid[i]), &port, &ports));
        // no number of ports without a valid one
        testrun(0 == ports);
    }

    // nothing of an invalid port is set
    port = 1;
    testrun(!ov_sdp_parse_media_port(LINE_SIZE("65536/2"), &port, &ports));
    testrun(0 == port);
    testrun(0 == ports);

    uint64_t number = 1;
    testrun(!ov_sdp_parse_number(NULL, 1, &number));
    testrun(!ov_sdp_parse_number("1", 0, &number));
    testrun(!ov_sdp_parse_number("1", 1, NULL));
    testrun(ov_sdp_parse_number("18446744073709551615", 20, &number));
    testrun(UINT64_MAX == number);
    testrun(!ov_sdp_parse_number("18446744073709551616", 20, &number));
    testrun(0 == number);

    // more digits than any number of 64 bit
    char zeros[80] = {0};
    memset(zeros, '0', 70);
    zeros[69] = '1';
    number = 1;
    testrun(!ov_sdp_parse_number(zeros, 70, &number));
    testrun(0 == number);
    number = 1;
    testrun(!ov_sdp_parse_number(zeros, 64, &number));
    testrun(0 == number);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool match_anything(const char *start, uint64_t length) {

    if (start || length) { /* unused */
    }
    return true;
}

/*----------------------------------------------------------------------------*/

int check_content_lines(void) {

    char *content = NULL;
    size_t length = 0;
    char *next = NULL;

    const char *line = "a=abc\r\nb=x";

    testrun(ov_sdp_parse_content_line(line, strlen(line), &content, &length,
                                      &next, 'a', ov_sdp_is_token));
    testrun(content == line + 2);
    testrun(3 == length);
    testrun(next == line + 7);

    // no match function, no next
    content = NULL;
    length = 0;
    testrun(ov_sdp_parse_content_line(line, strlen(line), &content, &length,
                                      NULL, 'a', NULL));
    testrun(content == line + 2);
    testrun(3 == length);

    testrun(!ov_sdp_parse_content_line(NULL, 10, &content, &length, &next, 'a',
                                       NULL));
    testrun(
        !ov_sdp_parse_content_line(line, 4, &content, &length, &next, 'a', NULL));
    testrun(
        !ov_sdp_parse_content_line(line, 10, &content, &length, &next, 0, NULL));

    // any failure resets what is given
    next = NULL;
    length = 1;
    testrun(
        !ov_sdp_parse_content_line(line, 10, NULL, &length, &next, 'a', NULL));
    testrun(0 == length);
    testrun(next == line);

    next = NULL;
    content = (char *)line;
    testrun(
        !ov_sdp_parse_content_line(line, 10, &content, NULL, &next, 'a', NULL));
    testrun(NULL == content);
    testrun(next == line);

    // wrong intro
    content = (char *)line;
    length = 1;
    next = NULL;
    testrun(!ov_sdp_parse_content_line(line, 10, &content, &length, &next, 'b',
                                       NULL));
    testrun(NULL == content);
    testrun(0 == length);
    testrun(next == line);

    content = (char *)line;
    length = 1;
    testrun(!ov_sdp_parse_content_line(line, 10, &content, &length, NULL, 'b',
                                       NULL));
    testrun(NULL == content);
    testrun(0 == length);

    // no line end within the size
    content = (char *)line;
    length = 1;
    next = NULL;
    testrun(
        !ov_sdp_parse_content_line(line, 6, &content, &length, &next, 'a', NULL));
    testrun(NULL == content);
    testrun(0 == length);
    testrun(next == line);

    // content does not match
    line = "a=a c\r\n";
    content = (char *)line;
    length = 1;
    next = NULL;
    testrun(!ov_sdp_parse_content_line(line, strlen(line), &content, &length,
                                       &next, 'a', ov_sdp_is_token));
    testrun(NULL == content);
    testrun(0 == length);
    testrun(next == line);

    /* i= */

    line = "i=some info\r\n";
    content = NULL;
    length = 0;
    testrun(ov_sdp_parse_information(line, strlen(line), &content, &length));
    testrun(content == line + 2);
    testrun(9 == length);
    testrun(validate_information(line, strlen(line)));

    testrun(!ov_sdp_parse_information(NULL, 13, &content, &length));
    testrun(!ov_sdp_parse_information(line, 4, &content, &length));
    testrun(!ov_sdp_parse_information(line, 13, NULL, &length));
    testrun(!ov_sdp_parse_information(line, 13, &content, NULL));
    testrun(!ov_sdp_parse_information(line, 12, &content, &length));
    testrun(!ov_sdp_parse_information("u=some info\r\n", 13, &content, &length));
    testrun(!ov_sdp_parse_information("i=some\0info\r\n", 13, &content, &length));
    testrun(!ov_sdp_parse_information("i=some\rinfo\r\n", 13, &content, &length));

    testrun(!validate_information(NULL, 13));
    testrun(!validate_information(line, 4));
    testrun(!validate_information(line, 12));
    testrun(!validate_information("i=some\0info\r\n", 13));

    /* u= */

    line = "u=http://openvocs.org/x?y=z\r\n";
    content = NULL;
    length = 0;
    testrun(ov_sdp_parse_uri(line, strlen(line), &content, &length));
    testrun(content == line + 2);
    testrun(strlen(line) - 4 == length);
    testrun(validate_uri(line, strlen(line)));

    testrun(!ov_sdp_parse_uri(NULL, 10, &content, &length));
    testrun(!ov_sdp_parse_uri(line, 4, &content, &length));
    testrun(!ov_sdp_parse_uri(line, 10, NULL, &length));
    testrun(!ov_sdp_parse_uri(line, 10, &content, NULL));
    // no line end, no intro
    testrun(!ov_sdp_parse_uri(line, strlen(line) - 1, &content, &length));
    testrun(!ov_sdp_parse_uri(LINE_SIZE("i=http://x\r\n"), &content, &length));
    testrun(!ov_sdp_parse_uri(LINE_SIZE("u:http://x\r\n"), &content, &length));
    // no uri
    testrun(!ov_sdp_parse_uri(LINE_SIZE("u=http://x y\r\n"), &content, &length));
    testrun(!ov_sdp_parse_uri(LINE_SIZE("u=http://x\ry\r\n"), &content, &length));
    testrun(!ov_sdp_parse_uri("u=http://x\0y\r\n", 14, &content, &length));

    testrun(!validate_uri(NULL, 10));
    testrun(!validate_uri(line, 4));
    testrun(!validate_uri(LINE_SIZE("u=http://x y\r\n")));
    testrun(!validate_uri(LINE_SIZE("e=http://x\r\n")));

    /* list of lines */

    line = "e=a@b.c\r\ne=d@e.f\r\nt=0 0\r\n";
    next = NULL;
    testrun(validate_content_list(line, strlen(line), &next, 'e',
                                  ov_sdp_is_email));
    testrun(next == line + 18);

    // ... which is the end of the input
    next = NULL;
    testrun(validate_content_list(line, 18, &next, 'e', ov_sdp_is_email));
    testrun(next == line + 18);

    next = NULL;
    testrun(validate_content_list(line, 9, &next, 'e', ov_sdp_is_email));
    testrun(next == line + 9);

    testrun(!validate_content_list(line, 18, NULL, 'e', ov_sdp_is_email));
    testrun(!validate_content_list(NULL, 18, &next, 'e', ov_sdp_is_email));
    testrun(!validate_content_list(line, 18, &next, 'e', NULL));
    testrun(!validate_content_list(line, 0, &next, 'e', ov_sdp_is_email));
    testrun(!validate_content_list(line, 18, &next, 'p', ov_sdp_is_email));
    // second line incomplete
    testrun(!validate_content_list(line, 17, &next, 'e', ov_sdp_is_email));
    testrun(!validate_content_list(line, 11, &next, 'e', ov_sdp_is_email));
    // second line invalid
    testrun(!validate_content_list(LINE_SIZE("e=a@b.c\r\ne=d e f\r\nt=0 0\r\n"),
                                   &next, 'e', ov_sdp_is_email));
    // a line without content is no line of a list
    testrun(!validate_content_list(LINE_SIZE("e=a@b.c\r\ne=\r\nt=0 0\r\n"),
                                   &next, 'e', match_anything));
    testrun(validate_content_list(LINE_SIZE("e=a@b.c\r\ne=x\r\nt=0 0\r\n"),
                                  &next, 'e', match_anything));

    /* some line */

    line = "x=abc\r\ny=d\r\n";
    next = NULL;
    testrun(ov_sdp_validate_line(line, strlen(line), &next));
    testrun(next == line + 7);

    testrun(!ov_sdp_validate_line(NULL, 12, &next));
    testrun(!ov_sdp_validate_line(line, 12, NULL));
    testrun(!ov_sdp_validate_line(line, 4, &next));
    testrun(!ov_sdp_validate_line(line, 6, &next));
    testrun(!ov_sdp_validate_line(LINE_SIZE("x:abc\r\n"), &next));
    testrun(!ov_sdp_validate_line(LINE_SIZE("x=abc\ny=d\r\n"), &next));
    testrun(!ov_sdp_validate_line(LINE_SIZE("\n=abc\r\n"), &next));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_head_lines(void) {

    /* v= */

    testrun(validate_version(LINE_SIZE("v=0\r\n")));
    testrun(!validate_version(NULL, 5));
    testrun(!validate_version("v=0\r\n", 4));
    testrun(!validate_version(LINE_SIZE("v=1\r\n")));
    testrun(!validate_version(LINE_SIZE("v=00\r\n")));
    testrun(!validate_version(LINE_SIZE("V=0\r\n")));
    testrun(!validate_version(LINE_SIZE("v=0\n\r\n")));

    /* s= */

    testrun(validate_session_name(LINE_SIZE("s=SDP Seminar\r\n")));
    testrun(validate_session_name(LINE_SIZE("s=-\r\n")));
    testrun(!validate_session_name(NULL, 5));
    testrun(!validate_session_name("s=-\r\n", 4));
    testrun(!validate_session_name(LINE_SIZE("x=SDP Seminar\r\n")));
    testrun(!validate_session_name(LINE_SIZE("s=SDP Seminar\n\n")));
    testrun(!validate_session_name(LINE_SIZE("s=SDP Seminar\r\r")));
    testrun(!validate_session_name(LINE_SIZE("s=SDP\rSeminar\r\n")));
    testrun(!validate_session_name("s=SDP\0Seminar\r\n", 15));

    /* k= */

    testrun(validate_key(LINE_SIZE("k=prompt\r\n")));
    testrun(validate_key(LINE_SIZE("k=clear:some key\r\n")));
    testrun(validate_key(LINE_SIZE("k=base64:AAAA\r\n")));
    testrun(validate_key(LINE_SIZE("k=uri:https://openvocs.org\r\n")));
    testrun(!validate_key(NULL, 10));
    testrun(!validate_key("k=prompt\r\n", 4));
    testrun(!validate_key(LINE_SIZE("x=prompt\r\n")));
    testrun(!validate_key(LINE_SIZE("k=prompt\n\n")));
    testrun(!validate_key(LINE_SIZE("k=prompt\r\r")));
    testrun(!validate_key(LINE_SIZE("k=promp\r\n")));
    testrun(!validate_key(LINE_SIZE("k=unknown:x\r\n")));
    testrun(!validate_key(LINE_SIZE("k=\r\n\r\n")));

    /* c= */

    testrun(validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4\r\n"), true, true));
    testrun(validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4"), true, false));
    testrun(validate_connection(LINE_SIZE("IN IP4 1.2.3.4\r\n"), false, true));
    testrun(validate_connection(LINE_SIZE("IN IP4 1.2.3.4"), false, false));
    testrun(validate_connection(LINE_SIZE("1 2 3"), false, false));

    testrun(!validate_connection(NULL, 18, true, true));
    testrun(!validate_connection("1 2 3", 4, false, false));
    testrun(!validate_connection(LINE_SIZE("x=IN IP4 1.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c:IN IP4 1.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4\n\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4\r\r"), true, true));
    // the intro is no part of the net type
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4\r\n"), false, true));
    // the line end is no part of the address
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4\r\n"), true, false));
    // items missing
    testrun(!validate_connection(LINE_SIZE("c=INIP41.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP41.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 \r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c= IP4 1.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN  1.2.3.4\r\n"), true, true));
    // items invalid
    testrun(!validate_connection(LINE_SIZE("c=I/N IP4 1.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP:4 1.2.3.4\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 1.2.3.4 5\r\n"), true, true));
    testrun(!validate_connection(LINE_SIZE("c=IN IP4 1.2\t3.4\r\n"), true, true));

    /* o= */

    testrun(validate_origin(LINE_SIZE("o=jdoe 2890844526 2890842807 IN IP4 "
                                      "10.47.16.5\r\n")));
    testrun(validate_origin(LINE_SIZE("o=- 1 2 n a x\r\n")));

    testrun(!validate_origin(NULL, 15));
    testrun(!validate_origin("o=- 1 2 n a x\r\n", 12));
    testrun(!validate_origin(LINE_SIZE("x=- 1 2 IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o:- 1 2 IN IP4 1.2.3.4\r\n")));
    // items missing
    testrun(!validate_origin(LINE_SIZE("o=-12INIP41.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 12INIP41.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2INIP41.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2 INIP41.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2 IN IP41.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o= 1 2 IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=-  2 IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1  IN IP4 1.2.3.4\r\n")));
    // items invalid
    testrun(!validate_origin(LINE_SIZE("o=- 1a 2 IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- -1 2 IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2x IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 +2 IN IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2 I/N IP4 1.2.3.4\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2 IN IP4 1.2.3.4 5\r\n")));
    testrun(!validate_origin(LINE_SIZE("o=- 1 2 IN IP4 1.2.3.4\n\n")));

    /* adjustment time of z= */

    testrun(ov_sdp_is_adjustment_time(LINE_SIZE("1234567890")));
    testrun(ov_sdp_is_adjustment_time(LINE_SIZE("98765432109")));
    testrun(!ov_sdp_is_adjustment_time(NULL, 10));
    testrun(!ov_sdp_is_adjustment_time(LINE_SIZE("123456789")));
    testrun(!ov_sdp_is_adjustment_time(LINE_SIZE("0123456789")));
    testrun(!ov_sdp_is_adjustment_time(LINE_SIZE("/123456789")));
    testrun(!ov_sdp_is_adjustment_time(LINE_SIZE(":123456789")));
    testrun(!ov_sdp_is_adjustment_time(LINE_SIZE("123456789x")));
    testrun(!ov_sdp_is_adjustment_time(LINE_SIZE("-123456789")));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_section_functions(void) {

    char *next = NULL;
    const char *line = NULL;

    /* t= r= z= */

    line = "t=0 0\r\n"
           "r=7d 1h 0 25h\r\n"
           "t=3034423619 3042462419\r\n"
           "z=2882844526 -1h 2898848070 0\r\n"
           "a=x\r\n";

    testrun(validate_time(line, strlen(line), &next));
    testrun(next == line + strlen(line) - 5);

    // end of the input
    next = NULL;
    testrun(validate_time(line, strlen(line) - 5, &next));
    testrun(next == line + strlen(line) - 5);

    next = NULL;
    testrun(validate_time(line, 7, &next));
    testrun(next == line + 7);

    testrun(!validate_time(NULL, 7, &next));
    testrun(!validate_time(line, 7, NULL));
    testrun(!validate_time(line, 4, &next));
    testrun(!validate_time(line, 6, &next));
    testrun(!validate_time(LINE_SIZE("x=0 0\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=00\r\n\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=1 0\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 1\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0 \r\n"), &next));
    // r= incomplete
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7d 1h 0"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7d\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7d 1h\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7x 1h 0\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7d 1x 0\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7d 1h 0x\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nr=7d 1h -1h\r\n"), &next));
    // z= incomplete
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nz=2882844526 -1h"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nz=2882844526\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nz=288284452 -1h\r\n"), &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nz=2882844526 -1x\r\n"), &next));
    testrun(
        !validate_time(LINE_SIZE("t=0 0\r\nz=2882844526 -1x 2898848070 0\r\n"),
                       &next));
    testrun(!validate_time(LINE_SIZE("t=0 0\r\nz=2882844526 -1h 2898848070\r\n"),
                           &next));

    // z= ends the time fields
    line = "t=0 0\r\nz=2882844526 -1h\r\nt=0 0\r\n";
    next = NULL;
    testrun(validate_time(line, strlen(line), &next));
    testrun(next == line + strlen(line) - 7);

    /* a= */

    line = "a=recvonly\r\na=rtpmap:0 PCMU/8000\r\na=x:y\r\nm=";
    next = NULL;
    testrun(validate_attributes(line, strlen(line), &next));
    testrun(next == line + strlen(line) - 2);

    next = NULL;
    testrun(validate_attributes(line, 12, &next));
    testrun(next == line + 12);

    testrun(!validate_attributes(NULL, 12, &next));
    testrun(!validate_attributes(line, 12, NULL));
    testrun(!validate_attributes(line, 4, &next));
    testrun(!validate_attributes(line, 11, &next));
    testrun(!validate_attributes(LINE_SIZE("b=recvonly\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a:recvonly\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a=recv only\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a=rtp map:0 PCMU/8000\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a=:0 PCMU/8000\r\n"), &next));
    // a value is at least one byte
    testrun(!validate_attributes(LINE_SIZE("a=rtpmap:\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a=rtpmap:0\rPCMU\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a=recvonly\r\na=se nd\r\n"), &next));
    testrun(!validate_attributes(LINE_SIZE("a=recvonly\r\na=sendonly"), &next));

    /* m= */

    line = "m=audio 49170/2 RTP/AVP 0 8 101\r\ni=x\r\n";
    next = NULL;
    testrun(validate_media(line, strlen(line), &next));
    testrun(next == line + strlen(line) - 5);

    line = "m=1 0 1 1\r\n";
    next = NULL;
    testrun(validate_media(line, strlen(line), &next));
    testrun(next == line + strlen(line));

    testrun(!validate_media(NULL, 11, &next));
    testrun(!validate_media(line, 10, &next));
    testrun(!validate_media(line, 11, NULL));
    testrun(!validate_media(LINE_SIZE("a=1 0 1 1\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m:1 0 1 1\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 udp 0"), &next));
    // items missing
    testrun(!validate_media(LINE_SIZE("m=audio1udp0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1udp0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 udp0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 udp \r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m= 1 udp 0\r\n"), &next));
    // items invalid
    testrun(!validate_media(LINE_SIZE("m=au/dio 1 udp 0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 65536 udp 0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1/0 udp 0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio -1 udp 0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 u:dp 0\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 udp 0 8/ 101\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 udp 0 8 10/1\r\n"), &next));
    testrun(!validate_media(LINE_SIZE("m=audio 1 udp 0 8 \r\n"), &next));

    /* m= with the lines of it */

    line = "m=audio 49170 RTP/AVP 0\r\n"
           "i=title\r\n"
           "c=IN IP4 1.2.3.4\r\n"
           "c=IN IP6 ::1\r\n"
           "b=AS:64\r\n"
           "b=CT:128\r\n"
           "k=prompt\r\n"
           "a=recvonly\r\n"
           "m=video 9 udp 99\r\n"
           "x=";

    next = NULL;
    testrun(validate_media_descriptions(line, strlen(line), &next));
    testrun(next == line + strlen(line) - 2);

    next = NULL;
    testrun(validate_media_descriptions(line, strlen(line) - 2, &next));
    testrun(next == line + strlen(line) - 2);

    // each of the lines MAY be the last one of the input
    size_t ends[] = {25, 34, 52, 66, 75, 85, 95, 107, 125};

    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {

        testrun('\n' == line[ends[i] - 1]);

        next = NULL;
        testrun(validate_media_descriptions(line, ends[i], &next));
        testrun(next == line + ends[i]);

        // ... but not an incomplete one
        testrun(!validate_media_descriptions(line, ends[i] - 1, &next));
        if (ends[i] + 3 < strlen(line))
            testrun(!validate_media_descriptions(line, ends[i] + 3, &next));
    }

    testrun(!validate_media_descriptions(NULL, 25, &next));
    testrun(!validate_media_descriptions(line, 25, NULL));
    testrun(!validate_media_descriptions(line, 10, &next));
    testrun(!validate_media_descriptions(LINE_SIZE("a=audio 49170 RTP/AVP 0\r\n"),
                                         &next));
    testrun(!validate_media_descriptions(LINE_SIZE("m=audio 49170 RTP/AVP\r\n"),
                                         &next));

    const char *invalid[] = {
        "m=audio 1 udp 0\r\ni=ti\rtle\r\n",
        "m=audio 1 udp 0\r\nc=IN IP4\r\n",
        "m=audio 1 udp 0\r\nc=IN IP4 1.2.3.4\r\nc=IN IP4 1 2\r\n",
        "m=audio 1 udp 0\r\nb=AS:x\r\n",
        "m=audio 1 udp 0\r\nb=AS:64\r\nb=CT\r\n",
        "m=audio 1 udp 0\r\nk=promp\r\n",
        "m=audio 1 udp 0\r\na=recv only\r\n",
        "m=audio 1 udp 0\r\na=recvonly\r\nm=video 1 udp\r\n",
        // order of the lines
        "m=audio 1 udp 0\r\nc=IN IP4 1.2.3.4\r\ni=title\r\n",
        "m=audio 1 udp 0\r\nk=prompt\r\nb=AS:64\r\n",
        "m=audio 1 udp 0\r\na=recvonly\r\nk=prompt\r\n",
        "m=audio 1 udp 0\r\ni=title\r\ni=title\r\n",
        "m=audio 1 udp 0\r\nk=prompt\r\nk=prompt\r\n",
    };

    const char *head = "v=0\r\no=- 1 2 IN IP4 1.2.3.4\r\ns=-\r\nt=0 0\r\n";

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        char buffer[512] = {0};
        int len = snprintf(buffer, sizeof(buffer), "%s%s", head, invalid[i]);
        testrun((0 < len) && ((size_t)len < sizeof(buffer)));

        // valid up to the first line
        testrun(ov_sdp_validate(buffer, strlen(head) + 17));
        testrun(!ov_sdp_validate(buffer, (size_t)len));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_validate_session_lines(void) {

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

    testrun(ov_sdp_validate(full, size));

    /* The input is valid, if it ends with one of the lines from t= on,
     * and it is invalid with any other size. */

    size_t valid = 0;

    const char *time = strstr(full, "t=");
    testrun(time);

    for (size_t len = 0; len < size; len++) {

        bool line_end = (len > 0) && ('\n' == full[len - 1]);
        bool expect = line_end && (full + len > time);

        testrun(expect == ov_sdp_validate(full, len));

        if (expect)
            valid++;
    }

    // t= r= z= k= a= m= m=
    testrun(7 == valid);

    /* One of the lines replaced with some invalid content. */

    struct {
        const char *line;
        const char *replacement;
    } changes[] = {
        {"v=0\r\n", "v=1\r\n"},
        {"v=0\r\n", "v=0\n\r\n"},
        {"o=jdoe 2890844526", "o=j doe 2890844526"},
        {"o=jdoe 2890844526", "o=jdoe 289084452x"},
        {"o=jdoe 2890844526", "x=jdoe 2890844526"},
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

    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {

        char buffer[1024] = {0};

        const char *at = strstr(full, changes[i].line);
        testrun(at);

        int len = snprintf(buffer, sizeof(buffer), "%.*s%s%s", (int)(at - full),
                           full, changes[i].replacement,
                           at + strlen(changes[i].line));

        testrun((0 < len) && ((size_t)len < sizeof(buffer)));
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
        testrun(ov_sdp_validate(buffer, (size_t)len));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* 1: valid and parsed, 0: neither, -1: validate and parse disagree */
static int sdp_valid_and_parsed(const char *sdp, size_t len) {

    bool valid = ov_sdp_validate(sdp, len);
    ov_sdp_session *session = ov_sdp_parse(sdp, len);
    bool parsed = (NULL != session);
    session = ov_sdp_session_free(session);

    if (valid != parsed) {
        fprintf(stderr, "%s, but %s: %.200s\n", valid ? "valid" : "NOT valid",
                parsed ? "parsed" : "NOT parsed", sdp);
        return -1;
    }

    return valid ? 1 : 0;
}

/*----------------------------------------------------------------------------*/

int check_valid_implies_parsed(void) {

    /* ov_sdp_validate took any run of digits as number and input of any
     * size, ov_sdp_parse refuses a number above UINT64_MAX (above
     * INTPTR_MAX for b=), of 64 digits or more, and input above 1 MiB:
     * "valid" did not say "will be parsed". */

    char intptr_max[32] = {0};
    char intptr_over[32] = {0};
    char intptr_under[32] = {0};
    snprintf(intptr_max, sizeof(intptr_max), "%" PRIu64,
             (uint64_t)INTPTR_MAX);
    snprintf(intptr_over, sizeof(intptr_over), "%" PRIu64,
             (uint64_t)INTPTR_MAX + 1);
    snprintf(intptr_under, sizeof(intptr_under), "%" PRIu64,
             (uint64_t)INTPTR_MAX - 1);

    // 62, 63 and 64 digits: the longest number parsed has 63
    char zeros62[63] = {0};
    char zeros63[64] = {0};
    char zeros64[65] = {0};
    memset(zeros62, '0', 62);
    memset(zeros63, '0', 63);
    memset(zeros64, '0', 64);
    zeros62[61] = '7';
    zeros63[62] = '7';
    zeros64[63] = '7';

    struct {
        const char *number;
        bool u64;    // a number of o=
        bool time;   // a number of t= (0 or at least 10 digits)
        bool intptr; // a number of b=
    } numbers[] = {
        {"0", true, true, true},
        {"1", true, false, true},
        {"999999999", true, false, true},
        {"1000000000", true, true, true},
        {"18446744073709551614", true, true, false},
        {"18446744073709551615", true, true, false},
        {"18446744073709551616", false, false, false},
        {"18446744073709551625", false, false, false},
        {"28446744073709551615", false, false, false},
        {"99999999999999999999", false, false, false},
        {"184467440737095516150", false, false, false},
        {"99999999999999999999999999999999999999", false, false, false},
        {intptr_under, true, true, true},
        {intptr_max, true, true, true},
        {intptr_over, true, true, false},
        {zeros62, true, false, true},
        {zeros63, true, false, true},
        {zeros64, false, false, false},
    };

    const char *formats[] = {
        // id and version of o=
        "v=0\r\no=- %s 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n",
        "v=0\r\no=- 1 %s IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n",
        // start and stop of t=, of the first and of a later line
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=%s 0\r\n",
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 %s\r\n",
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nt=%s 0\r\n",
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nt=0 %s\r\n",
        // b= of the session and of a media description
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nb=AS:%s\r\nt=0 0\r\n",
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nb=AS:1\r\nb=CT:%s\r\n"
        "t=0 0\r\n",
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
        "m=audio 1 RTP/AVP 0\r\nb=AS:%s\r\n",
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
        "m=audio 1 RTP/AVP 0\r\nm=audio 3 RTP/AVP 0\r\nb=AS:1\r\nb=CT:%s\r\n",
    };

    for (size_t f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {

        for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {

            char sdp[400] = {0};

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
            int len = snprintf(sdp, sizeof(sdp), formats[f], numbers[i].number);
#pragma GCC diagnostic pop

            testrun((len > 0) && ((size_t)len < sizeof(sdp)));

            bool expect = numbers[i].u64;
            if ((f >= 2) && (f <= 5))
                expect = numbers[i].time;
            if (f >= 6)
                expect = numbers[i].intptr;

            int r = sdp_valid_and_parsed(sdp, (size_t)len);

            if (r != (expect ? 1 : 0)) {
                fprintf(stderr, "expected %s: %s\n",
                        expect ? "valid" : "NOT valid", sdp);
                testrun(false);
            }
        }
    }

    /* The size: 1 MiB is read, a byte more is not. The input is of the
     * exact size on the heap. */

    const size_t limit = 1024 * 1024;
    const char *head = "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n";
    char line[520] = {0};
    memcpy(line, "a=x:", 4);
    memset(line + 4, '0', 500);
    memcpy(line + 504, "\r\n", 2);

    const size_t sizes[] = {limit - 1, limit, limit + 1, 2 * limit};
    const int expect[] = {1, 1, 0, 0};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {

        char *buffer = malloc(sizes[i]);
        testrun(buffer);

        size_t used = strlen(head);
        memcpy(buffer, head, used);

        // full lines, and one of the length which is left
        while (sizes[i] - used >= 2 * strlen(line)) {
            memcpy(buffer + used, line, strlen(line));
            used += strlen(line);
        }

        size_t left = sizes[i] - used;
        testrun(left >= strlen(line));
        memset(buffer + used, 'y', left);
        memcpy(buffer + used, "a=x:", 4);
        memcpy(buffer + sizes[i] - 2, "\r\n", 2);

        int r = sdp_valid_and_parsed(buffer, sizes[i]);
        free(buffer);

        if (r != expect[i])
            fprintf(stderr, "size %zu: %i\n", sizes[i], r);
        testrun(r == expect[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sdp_validate);
    testrun_test(check_time);
    testrun_test(check_attribute);
    testrun_test(check_parse_number);
    testrun_test(check_media_descriptions);
    testrun_test(test_ov_sdp_repeat_line_bounds);
    testrun_test(test_ov_sdp_zone_negative_offsets);
    testrun_test(test_ov_sdp_trailing_content);
    testrun_test(test_ov_sdp_section_bounds);
    testrun_test(test_ov_sdp_repeated_bandwidth);
    testrun_test(check_many_bandwidth_types);
    testrun_test(check_email_brackets);
    testrun_test(check_validate_exact_buffers);
    testrun_test(check_long_numbers);
    testrun_test(check_line_frame);
    testrun_test(check_media_port);
    testrun_test(check_content_lines);
    testrun_test(check_head_lines);
    testrun_test(check_section_functions);
    testrun_test(check_validate_session_lines);

    testrun_test(check_valid_implies_parsed);

    return testrun_counter;
}

testrun_run(all_tests);
