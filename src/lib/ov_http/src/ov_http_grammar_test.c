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
        @file           ov_http_grammar_test.c
        @author         Markus Töpfer

        @date           2020-12-10

        Unit tests for ov_http_grammar.c.

        ------------------------------------------------------------------------
*/
#include "ov_http_grammar.c"
#include <ov_test/testrun.h>

int check_http_is_separator(void) {

    for (uint8_t i = 0; i < 0xFF; i++) {

        switch (i) {

        case '(':
        case ')':
        case '<':
        case '>':
        case '@':
        case ',':
        case ';':
        case ':':
        case 0x5C:
        case 0x22:
        case '/':
        case '[':
        case ']':
        case '?':
        case '=':
        case '{':
        case '}':
        case 0x20:
        case 0x09:
            testrun(http_is_separator(i));
            break;
        default:
            testrun(!http_is_separator(i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_token_string(void) {

    char *str = "sometext";

    testrun(ov_http_i_is_token_string((uint8_t *)str, strlen(str)));

    str = "some text";
    testrun(!ov_http_i_is_token_string((uint8_t *)str, strlen(str)));

    str = "{";
    testrun(!ov_http_i_is_token_string((uint8_t *)str, strlen(str)));

    str = "x{";
    testrun(!ov_http_i_is_token_string((uint8_t *)str, strlen(str)));

    str = "some{text";
    testrun(!ov_http_i_is_token_string((uint8_t *)str, strlen(str)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_whitespace(void) {

    for (uint8_t i = 0; i < 0xFF; i++) {

        switch (i) {

        case 0x20:
        case 0x09:
            testrun(ov_http_i_is_whitespace(i));
            break;
        default:
            testrun(!ov_http_i_is_whitespace(i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_control(void) {

    for (int i = 0; i < 0xFF; i++) {

        if (i < 32) {
            testrun(http_is_control(i));
        } else if (i == 127) {
            testrun(http_is_control(i));
        } else {
            testrun(!http_is_control(i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_text(void) {
    /*
        char *str = "some text";

        testrun(http_is_text((uint8_t *)str, strlen(str)));

        str = "some text\r\n with \r\n\tlinear whitespace \r\n x";
        testrun(http_is_text((uint8_t *)str, strlen(str)));

        str = "some text\r\n with \r\n\tlinear whitespace error\r\n";
        testrun(!http_is_text((uint8_t *)str, strlen(str)));

        str = "some text\r\n with \r\n\tlinear whitespace and control \t
       failure"; testrun(!http_is_text((uint8_t *)str, strlen(str)));

        str = "some text\r\n with \r\n\tlinear whitespace and quoted pair \\\r
       failure"; testrun(!http_is_text((uint8_t *)str, strlen(str)));

        str = "some text\r\n with \r\n\tlinear whitespace and quoted pair \\\"
       failure"; testrun(!http_is_text((uint8_t *)str, strlen(str)));

        str = "some text\r\n with \r\n\tlinear whitespace and qd \\\" pair \\\"
       success"; testrun(http_is_text((uint8_t *)str, strlen(str)));
    */
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_token(void) {

    for (uint8_t i = 0; i < 0xFF; i++) {

        if (isdigit(i)) {
            testrun(http_is_token(i));
        } else if (isalpha(i)) {
            testrun(http_is_token(i));
        } else if (http_is_control(i)) {
            testrun(!http_is_token(i));
        } else if (http_is_separator(i)) {
            testrun(!http_is_token(i));
        } else if (i < 127) {
            testrun(http_is_token(i));
        } else {
            testrun(!http_is_token(i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_field_content(void) {

    // char buffer[100] = {0};

    char *str = "some text";

    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "\"some quoted text\"";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "AB \"some quoted text\" CD";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "AB \"some quoted text CD";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "AB \" (/)[]|{}} $%some quoted text CD";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "AB \"some quoted \\x text\" CD";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "AB\\x \"some quoted \\x text\" \\x CD";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "\"some quoted \\x text\"";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    str = "\"some quoted \\x text\" abcd \"some quoted \\x text\"";
    testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

    /*

        buffer[0] = 'A';
        buffer[1] = 'B';
        buffer[2] = 0x5C; //  \x
        buffer[3] = 'x';
        buffer[4] = 0x5C; //  \x
        buffer[5] = 'x';
        buffer[6] = 0x5C; //  \x
        buffer[7] = 'x';
        buffer[8] = 0x5C; //  \x
        buffer[9] = 'x';
        buffer[10] = 'C'; //  \x
        buffer[11] = 'D';
        buffer[12] = 0x5C; //  \x
        buffer[13] = 'x';
        buffer[14] = 'E';
        buffer[15] = 'F';

        // incomplete quoted string
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 13));

        // complete quoted string
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 14));
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 15));
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 16));

        memset(buffer, 0, 100);

        buffer[0] = 'A';
        buffer[1] = '"';
        buffer[2] = '\t';
        buffer[3] = 'x';
        buffer[4] = '"';
        buffer[5] = 'B';
        buffer[6] = 0x5C; //  \x
        buffer[7] = 'x';
        buffer[8] = 0x5C; //  \x
        buffer[9] = 'x';

        // complete quoted string with linear whitespace
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 10));

        memset(buffer, 0, 100);

        buffer[0] = 'A';
        buffer[1] = '"';
        buffer[2] = '\r';
        buffer[3] = '\n';
        buffer[4] = ' ';
        buffer[5] = 'B';
        buffer[6] = 0x5C; //  \x
        buffer[7] = 'x';
        buffer[8] = '"';
        buffer[9] = 'x';

        // quoted string with linear whitespace
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 10));

        str = "token!#$";
        testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

        str = "token!#$ with separator () {} // <token ! in separator>";
        testrun(ov_http_i_is_field_content((uint8_t *)str, strlen(str)));

        memset(buffer, 0, 100);
        buffer[0] = 'A';
        buffer[1] = '\r';
        buffer[2] = '\n';
        buffer[3] = ' ';
        buffer[4] = 0x5C;
        buffer[5] = '(';
        buffer[6] = 0x5C; //  \x
        buffer[7] = 'x';
        buffer[8] = 0x5C; //  \x
        buffer[9] = 'x';
        buffer[10] = ')';
        buffer[11] = '?';
        buffer[12] = 0x5C; //  \x
        buffer[13] = 'x';

        // multiples quoted strings mixed with token and separator
        testrun(ov_http_i_is_field_content((uint8_t *)buffer, 14));
    */
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_qd_char(void) {

    for (size_t i = 0; i < 0xff; i++) {

        // fprintf(stdout, "i %i\n", i);

        if (i >= 0x80) {
            // obs-text
            testrun(http_is_qd_char(i));

        } else if (i == 0x5C) {

            testrun(!http_is_qd_char(i));

        } else if ((i >= 0x5C) && (i <= 0x7E)) {

            testrun(http_is_qd_char(i));

        } else if ((i >= 0x23) && (i <= 0x5B)) {

            testrun(http_is_qd_char(i));

        } else {

            switch (i) {

            case 0x20: // space
            case 0x09: // HTAB
            case '!':
            case '#':
            case '-':
            case '[':
            case ']':
            case '~':
                testrun(http_is_qd_char(i));
                break;
            default:
                testrun(!http_is_qd_char(i));
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_quoted_pair(void) {

    uint8_t buffer[10] = {0};

    buffer[0] = 0x5C;
    buffer[1] = 0x09;
    buffer[2] = 'a';

    testrun(!http_is_quoted_pair(NULL, 0));
    testrun(!http_is_quoted_pair(NULL, 2));
    testrun(!http_is_quoted_pair(buffer, 0));
    testrun(!http_is_quoted_pair(buffer, 1));
    testrun(http_is_quoted_pair(buffer, 2));
    testrun(http_is_quoted_pair(buffer, 3));
    testrun(http_is_quoted_pair(buffer, 4));
    testrun(http_is_quoted_pair(buffer, 5));

    for (size_t i = 0; i < 0xff; i++) {

        buffer[1] = i;

        if (ov_http_i_is_whitespace(i)) {
            testrun(http_is_quoted_pair(buffer, 2));
        } else if (http_is_control(i)) {
            testrun(!http_is_quoted_pair(buffer, 2));
        } else {
            testrun(http_is_quoted_pair(buffer, 2));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_http_is_quoted_string(void) {

    char *string = "\"test\"";

    testrun(!ov_http_i_is_quoted_string(NULL, 0));
    testrun(!ov_http_i_is_quoted_string((uint8_t *)string, 0));
    testrun(!ov_http_i_is_quoted_string(NULL, strlen(string)));

    testrun(ov_http_i_is_quoted_string((uint8_t *)string, strlen(string)));

    // no closing dquote
    testrun(!ov_http_i_is_quoted_string((uint8_t *)string, strlen(string) - 1));
    // no opennig dquote
    string = "test\"";
    testrun(!ov_http_i_is_quoted_string((uint8_t *)string, strlen(string)));

    string = "\"some text \"";
    testrun(ov_http_i_is_quoted_string((uint8_t *)string, strlen(string)));

    // quoted pair contained
    string = "\"some text with \\\t quoted htab\"";
    testrun(ov_http_i_is_quoted_string((uint8_t *)string, strlen(string)));

    // incomplete quoted pair contained
    string = "\"some text with \\\"";
    testrun(!ov_http_i_is_quoted_string((uint8_t *)string, strlen(string)));

    // multiple quoted pair contained
    string = "\"some \\\ttext \\\twith \\\t quoted htab\"";
    testrun(ov_http_i_is_quoted_string((uint8_t *)string, strlen(string)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_offset_http_whitespace_front(void) {

    char *string = "test";
    uint8_t *out = NULL;

    testrun(!offset_http_whitespace_front(NULL, 0));
    testrun(!offset_http_whitespace_front((uint8_t *)string, 0));
    testrun(!offset_http_whitespace_front(NULL, strlen(string)));

    out = offset_http_whitespace_front((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string);

    //        012345
    string = " \t  test";
    out = offset_http_whitespace_front((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string + 4);

    //        012345
    string = " \t  ";
    out = offset_http_whitespace_front((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string + 4);

    //        012345
    string = " \n  ";
    out = offset_http_whitespace_front((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string + 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_offset_http_whitespace_end(void) {

    char *string = "test";
    uint8_t *out = NULL;

    testrun(!offset_http_whitespace_end(NULL, 0));
    testrun(!offset_http_whitespace_end((uint8_t *)string, 0));
    testrun(!offset_http_whitespace_end(NULL, strlen(string)));

    out = offset_http_whitespace_end((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string + 3);

    //        012345
    string = "test \t  ";
    out = offset_http_whitespace_end((uint8_t *)string, strlen(string));
    testrun(*out == 't');
    testrun(out == (uint8_t *)string + 3);

    //        012345
    string = " \t  ";
    out = offset_http_whitespace_end((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string);

    //        012345
    string = " \n  ";
    out = offset_http_whitespace_end((uint8_t *)string, strlen(string));
    testrun(out == (uint8_t *)string + 1);
    testrun(*out == '\n');

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_pointer_parse_comma_list_item(void) {

    char *str = "test";
    uint8_t *out = NULL;
    size_t len = 0;
    uint8_t *next = NULL;

    testrun(!ov_http_pointer_parse_comma_list_item(NULL, 0, NULL, NULL, NULL));
    testrun(!ov_http_pointer_parse_comma_list_item(NULL, strlen(str), &out,
                                                   &len, &next));
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, 0, &out,
                                                   &len, &next));
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   NULL, &len, &next));
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, NULL, &next));

    /* Regression: NUL byte before comma must return false (not UB pointer diff) */
    const uint8_t nul_comma[3] = {0x00, ',', 'a'};
    testrun(!ov_http_pointer_parse_comma_list_item(nul_comma, sizeof(nul_comma),
                                                   &out, &len, &next));
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, &len, NULL));

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str);
    testrun(len == strlen(str));
    testrun(next == NULL);

    //     01-23456789012345678901234567890
    str = " \t whitespace front and back \t ";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str + 3);
    testrun(len == 25);
    testrun(next == NULL);

    //     01-23456789012345678901234567890
    str = " \t whitespace , front and back \t ";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str + 3);
    testrun(len == 10);
    testrun(next == (uint8_t *)str + 15);

    //     0123456789012345678901234567890
    str = "a,b,c";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str);
    testrun(len == 1);
    testrun(next == (uint8_t *)str + 2);

    //     0123456789012345678901234567890
    str = "a, b,c";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str);
    testrun(len == 1);
    testrun(next == (uint8_t *)str + 2);

    //     0123456789012345678901234567890
    str = "a , b,c";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str);
    testrun(len == 1);
    testrun(next == (uint8_t *)str + 3);

    //     0123456789012345678901234567890
    str = " a , b,c";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str + 1);
    testrun(len == 1);
    testrun(next == (uint8_t *)str + 4);

    /* do not check for valid content */
    //     0123456789012345678901234567890
    str = "\ra , b,c";

    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));

    testrun(out == (uint8_t *)str);
    testrun(len == 2);
    testrun(next == (uint8_t *)str + 4);

    /* false with empty */
    //     0123456789012345678901234567890
    str = ",,b,c";

    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, &len, &next));

    str = "";
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, &len, &next));

    str = " ";
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, &len, &next));

    str = " ,";
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, &len, &next));

    str = " \t    ,";
    testrun(!ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                   &out, &len, &next));

    //     01-2345678
    str = " \t    a,";
    testrun(ov_http_pointer_parse_comma_list_item((uint8_t *)str, strlen(str),
                                                  &out, &len, &next));
    testrun(out == (uint8_t *)str + 6);
    testrun(len == 1);
    testrun(next == (uint8_t *)str + 8);

    /* check usage */

    //     01-234-567-890-123-456-
    str = " \ta \t, \tb \t, \tc \t";

    uint8_t *ptr = (uint8_t *)str;
    size_t str_len = strlen(str);

    testrun(ov_http_pointer_parse_comma_list_item(
        ptr, str_len - (ptr - (uint8_t *)str), &out, &len, &ptr));
    testrun(ptr == (uint8_t *)str + 6);
    testrun(out == (uint8_t *)str + 2);
    testrun(len == 1);

    testrun(ov_http_pointer_parse_comma_list_item(
        (uint8_t *)ptr, str_len - (ptr - (uint8_t *)str), &out, &len, &ptr));
    testrun(ptr == (uint8_t *)str + 12);
    testrun(out == (uint8_t *)str + 8);
    testrun(len == 1);

    testrun(ov_http_pointer_parse_comma_list_item(
        (uint8_t *)ptr, str_len - (ptr - (uint8_t *)str), &out, &len, &ptr));
    testrun(ptr == NULL);
    testrun(out == (uint8_t *)str + 14);
    testrun(len == 1);

    testrun(!ov_http_pointer_parse_comma_list_item(
        (uint8_t *)ptr, len - (ptr - (uint8_t *)str), &out, &len, &ptr));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_pointer_find_item_in_comma_list(void) {

    uint8_t *str = (uint8_t *)"test";
    size_t len = strlen((char *)str);

    uint8_t *name = (uint8_t *)"test";
    size_t name_len = strlen((char *)name);

    testrun(!ov_http_pointer_find_item_in_comma_list(NULL, len, name, name_len,
                                                     true));
    testrun(
        !ov_http_pointer_find_item_in_comma_list(str, 0, name, name_len, true));
    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, NULL, name_len,
                                                     true));
    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name, 0, true));

    const uint8_t *out = NULL;
    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out);
    testrun(out == str);

    out = ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                  false);
    testrun(out);
    testrun(out == str);

    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name,
                                                     name_len - 1, true));
    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name,
                                                     name_len - 1, false));

    name = (uint8_t *)"Test";
    name_len = strlen((char *)name);

    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                     false));
    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out);
    testrun(out == str);

    str = (uint8_t *)" \t test";
    len = strlen((char *)str);

    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                     false));
    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out);
    testrun(out == str + 3);

    // check first match

    //     01-2345-67890123456
    str = (uint8_t *)" \tx, \t test, Test";
    len = strlen((char *)str);

    out = ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                  false);
    testrun(out);
    testrun(out == str + 13);

    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out);
    testrun(out == str + 7);

    str = (uint8_t *)" \tx, \t test, test";
    len = strlen((char *)str);

    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                     false));
    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out);
    testrun(out == str + 7);

    // empty elements are skipped (RFC 9110 5.6.1)

    name = (uint8_t *)"Upgrade";
    name_len = strlen((char *)name);

    //               0123456789012345678
    str = (uint8_t *)"keep-alive,, Upgrade";
    len = strlen((char *)str);
    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out == str + 13);

    str = (uint8_t *)", ,keep-alive, 	 ,Upgrade,";
    len = strlen((char *)str);
    out =
        ov_http_pointer_find_item_in_comma_list(str, len, name, name_len, true);
    testrun(out == str + 18);

    str = (uint8_t *)"keep-alive,,  ";
    len = strlen((char *)str);
    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                     true));

    str = (uint8_t *)",";
    len = strlen((char *)str);
    testrun(!ov_http_pointer_find_item_in_comma_list(str, len, name, name_len,
                                                     true));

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

    testrun_test(check_http_is_separator);
    testrun_test(check_http_is_token);
    testrun_test(check_http_is_token_string);
    testrun_test(check_http_is_whitespace);
    testrun_test(check_http_is_control);
    testrun_test(check_http_is_text);
    testrun_test(check_http_is_field_content);
    testrun_test(check_http_is_qd_char);
    testrun_test(check_http_is_quoted_pair);
    testrun_test(check_http_is_quoted_string);
    testrun_test(check_offset_http_whitespace_front);
    testrun_test(check_offset_http_whitespace_end);
    testrun_test(test_ov_http_pointer_parse_comma_list_item);
    testrun_test(test_ov_http_pointer_find_item_in_comma_list);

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
