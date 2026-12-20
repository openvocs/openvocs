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
        @file           ov_sip_grammar_test.c
        @author         Markus Töpfer

        @date           2026-12-11

        Unit tests for ov_sip_grammar.c: the character classes of
        RFC 3261 section 25.1 and the lookup of header.

        ------------------------------------------------------------------------
*/
#include "ov_sip_grammar.c"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static bool token(const char *string) {

    return ov_sip_i_is_token_string((const uint8_t *)string, strlen(string));
}

/*----------------------------------------------------------------------------*/

static bool reason(const char *string) {

    return ov_sip_i_is_reason_phrase((const uint8_t *)string, strlen(string));
}

/*----------------------------------------------------------------------------*/

static bool content(const char *string) {

    return ov_sip_i_is_field_content((const uint8_t *)string, strlen(string));
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_i_is_whitespace(void) {

    for (unsigned i = 0; i < 256; i++) {

        bool expect = (' ' == i) || ('\t' == i);
        testrun(expect == ov_sip_i_is_whitespace((uint8_t)i));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_i_skip_whitespace(void) {

    const uint8_t *text = (const uint8_t *)" \t  abc ";
    size_t size = strlen((const char *)text);

    const uint8_t *ptr = ov_sip_i_skip_whitespace(text, &size);
    testrun(ptr == text + 4);
    testrun(4 == size);

    // nothing to skip
    ptr = ov_sip_i_skip_whitespace(ptr, &size);
    testrun(ptr == text + 4);
    testrun(4 == size);

    // whitespace only: the end, and not one byte behind it
    const uint8_t *blank = (const uint8_t *)"   x";
    size = 3;
    ptr = ov_sip_i_skip_whitespace(blank, &size);
    testrun(ptr == blank + 3);
    testrun(0 == size);

    // nothing is read with a size of 0: the byte is whitespace, but
    // behind the end
    size = 0;
    ptr = ov_sip_i_skip_whitespace(blank, &size);
    testrun(ptr == blank);
    testrun(0 == size);

    // the bound within whitespace
    size = 2;
    ptr = ov_sip_i_skip_whitespace(blank, &size);
    testrun(ptr == blank + 2);
    testrun(0 == size);

    // CR and LF are no whitespace here
    const uint8_t *crlf = (const uint8_t *)"\r\n a";
    size = 4;
    testrun(crlf == ov_sip_i_skip_whitespace(crlf, &size));
    testrun(4 == size);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_i_is_token_string(void) {

    testrun(!ov_sip_i_is_token_string(NULL, 0));
    testrun(!ov_sip_i_is_token_string(NULL, 5));
    testrun(!ov_sip_i_is_token_string((const uint8_t *)"abc", 0));

    testrun(token("INVITE"));
    testrun(token("a"));
    testrun(token("Call-ID"));
    testrun(token("z9hG4bK776asdhds"));

    /* token = 1*(alphanum / "-" / "." / "!" / "%" / "*" / "_" / "+" / "`"
     *           / "'" / "~" ) */

    testrun(token("-.!%*_+`'~"));
    testrun(token("abcdefghijklmnopqrstuvwxyz"));
    testrun(token("ABCDEFGHIJKLMNOPQRSTUVWXYZ"));
    testrun(token("0123456789"));

    /* each byte on its own: the ones of the rule above, and no other */

    const char *allowed = "-.!%*_+`'~";

    for (unsigned i = 1; i < 256; i++) {

        uint8_t byte = (uint8_t)i;

        bool expect = ((i < 128) && isalnum((int)i)) ||
                      ((i < 128) && (NULL != strchr(allowed, (int)i)));

        testrun(expect == ov_sip_i_is_token_string(&byte, 1));
    }

    uint8_t zero = 0;
    testrun(!ov_sip_i_is_token_string(&zero, 1));

    // separators, whitespace and control characters within a token
    testrun(!token("a b"));
    testrun(!token("a\tb"));
    testrun(!token("a:b"));
    testrun(!token("a;b"));
    testrun(!token("a=b"));
    testrun(!token("a,b"));
    testrun(!token("a/b"));
    testrun(!token("a@b"));
    testrun(!token("a\"b"));
    testrun(!token("<a>"));
    testrun(!token("(a)"));
    testrun(!token("[a]"));
    testrun(!token("{a}"));
    testrun(!token("a?b"));
    testrun(!token("a\\b"));
    testrun(!token("a\r\n"));
    testrun(!token(" a"));
    testrun(!token("a "));

    // only the length given is looked at
    testrun(ov_sip_i_is_token_string((const uint8_t *)"abc def", 3));
    testrun(!ov_sip_i_is_token_string((const uint8_t *)"abc def", 4));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_i_is_reason_phrase(void) {

    // an empty phrase is a phrase
    testrun(ov_sip_i_is_reason_phrase((const uint8_t *)"OK", 0));
    testrun(reason(""));

    testrun(reason("OK"));
    testrun(reason("Call/Transaction Does Not Exist"));
    testrun(reason("Not\tAcceptable Here"));
    testrun(reason(" leading and trailing "));
    testrun(reason("Besetzt: bitte sp\xc3\xa4ter (486) !?;,=<>\"@"));
    testrun(reason("100% %41"));

    // no control characters, CR and LF included
    testrun(!reason("OK\r\n"));
    testrun(!reason("O\rK"));
    testrun(!reason("O\nK"));
    testrun(!reason("O\x01K"));
    testrun(!reason("O\x1fK"));
    testrun(!reason("O\x7fK"));

    const uint8_t with_zero[] = {'O', 0, 'K'};
    testrun(!ov_sip_i_is_reason_phrase(with_zero, sizeof(with_zero)));

    // only the length given is looked at
    testrun(ov_sip_i_is_reason_phrase((const uint8_t *)"OK\r\n", 2));
    testrun(!ov_sip_i_is_reason_phrase((const uint8_t *)"OK\r\n", 3));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_i_is_field_content(void) {

    testrun(content(""));
    testrun(ov_sip_i_is_field_content((const uint8_t *)"x", 0));

    testrun(content("Alice <sip:alice@atlanta.com>;tag=1928301774"));
    testrun(content("  spaces\tand tabs  "));
    testrun(content("UTF-8: \xc3\xa4\xc3\xb6\xc3\xbc"));
    testrun(content("a"));

    /* A folded line (LWS: CRLF followed by whitespace) is content, a
     * line end which is not followed by whitespace is none */

    testrun(content("one\r\n two"));
    testrun(content("one\r\n\ttwo"));
    testrun(content("one\r\n  two\r\n three"));
    testrun(content("\r\n folded at the start"));

    testrun(!content("one\r\ntwo"));
    testrun(!content("one\r\n"));
    testrun(!content("one\r"));
    testrun(!content("one\n two"));
    testrun(!content("one\r two"));
    testrun(!content("\r\n"));
    testrun(!content("\r\n\r\n "));

    // other control characters
    testrun(!content("a\x01"));
    testrun(!content("\x1f"));
    testrun(!content("a\x7f" "b"));

    const uint8_t with_zero[] = {'a', 0, 'b'};
    testrun(!ov_sip_i_is_field_content(with_zero, sizeof(with_zero)));

    /* The bound: a fold which is cut by the length is no fold, and
     * nothing behind the length is read */

    const uint8_t *folded = (const uint8_t *)"ab\r\n c";

    testrun(ov_sip_i_is_field_content(folded, 2));
    testrun(!ov_sip_i_is_field_content(folded, 3));
    testrun(!ov_sip_i_is_field_content(folded, 4));
    testrun(ov_sip_i_is_field_content(folded, 5));
    testrun(ov_sip_i_is_field_content(folded, 6));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_header header(const char *name, const char *value) {

    return (ov_sip_header){
        .name = {.start = (const uint8_t *)name, .length = strlen(name)},
        .value = {.start = (const uint8_t *)value, .length = strlen(value)}};
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_header_get(void) {

    ov_sip_header array[7] = {0};

    array[0] = header("Via", "one");
    array[1] = header("To", "bob");
    // array[2] is not set: a slot which is not used
    array[3] = header("VIA", "two");
    array[4] = header("Call-ID", "id");
    array[5] = header("via", "three");
    array[6] = header("Vi", "no via");

    const size_t size = sizeof(array) / sizeof(array[0]);

    size_t index = 0;

    testrun(!ov_sip_header_get_next(NULL, size, &index, "Via"));
    testrun(!ov_sip_header_get_next(array, 0, &index, "Via"));
    testrun(!ov_sip_header_get_next(array, size, NULL, "Via"));
    testrun(!ov_sip_header_get_next(array, size, &index, NULL));
    testrun(0 == index);

    /* each header of a name, without case, in the order of the array */

    const ov_sip_header *found =
        ov_sip_header_get_next(array, size, &index, "Via");
    testrun(found == &array[0]);
    testrun(1 == index);

    found = ov_sip_header_get_next(array, size, &index, "Via");
    testrun(found == &array[3]);
    testrun(4 == index);

    found = ov_sip_header_get_next(array, size, &index, "Via");
    testrun(found == &array[5]);
    testrun(6 == index);

    // "Vi" is no "Via": the whole name is compared
    testrun(!ov_sip_header_get_next(array, size, &index, "Via"));
    testrun(6 == index);

    // an index behind the array
    index = size;
    testrun(!ov_sip_header_get_next(array, size, &index, "Via"));
    index = size + 10;
    testrun(!ov_sip_header_get_next(array, size, &index, "Via"));

    // only size items are looked at
    index = 1;
    testrun(!ov_sip_header_get_next(array, 3, &index, "Via"));

    index = 0;
    testrun(&array[6] == ov_sip_header_get_next(array, size, &index, "vi"));
    index = 0;
    testrun(!ov_sip_header_get_next(array, size, &index, "V"));
    index = 0;
    testrun(!ov_sip_header_get_next(array, size, &index, "Viaa"));
    index = 0;
    testrun(!ov_sip_header_get_next(array, size, &index, ""));
    index = 0;
    testrun(!ov_sip_header_get_next(array, size, &index, "From"));

    /* the first one */

    testrun(&array[0] == ov_sip_header_get(array, size, "VIA"));
    testrun(&array[1] == ov_sip_header_get(array, size, "to"));
    testrun(&array[4] == ov_sip_header_get(array, size, "call-id"));
    testrun(!ov_sip_header_get(array, size, "From"));
    testrun(!ov_sip_header_get(NULL, size, "Via"));
    testrun(!ov_sip_header_get(array, 0, "Via"));
    testrun(!ov_sip_header_get(array, size, NULL));

    /* the one and only */

    testrun(&array[1] == ov_sip_header_get_unique(array, size, "To"));
    testrun(&array[4] == ov_sip_header_get_unique(array, size, "CALL-ID"));
    testrun(&array[6] == ov_sip_header_get_unique(array, size, "Vi"));

    // there, but more than once
    testrun(!ov_sip_header_get_unique(array, size, "Via"));

    // ... which is one only within the first three
    testrun(&array[0] == ov_sip_header_get_unique(array, 3, "Via"));

    testrun(!ov_sip_header_get_unique(array, size, "From"));
    testrun(!ov_sip_header_get_unique(NULL, size, "To"));
    testrun(!ov_sip_header_get_unique(array, 0, "To"));
    testrun(!ov_sip_header_get_unique(array, size, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_linear_whitespace(void) {

    const uint8_t *fold = (const uint8_t *)"\r\n x";
    const uint8_t *tab = (const uint8_t *)"\r\n\tx";
    const uint8_t *none = (const uint8_t *)"\r\nx ";

    testrun(!is_linear_whitespace(NULL, 3));
    testrun(!is_linear_whitespace(fold, 0));
    testrun(!is_linear_whitespace(fold, 2));
    testrun(is_linear_whitespace(fold, 3));
    testrun(is_linear_whitespace(fold, 4));
    testrun(is_linear_whitespace(tab, 3));
    testrun(!is_linear_whitespace(none, 4));
    testrun(!is_linear_whitespace((const uint8_t *)"\n\r x", 4));
    testrun(!is_linear_whitespace((const uint8_t *)"\r\r x", 4));
    testrun(!is_linear_whitespace((const uint8_t *)" \r\n ", 4));

    testrun(NULL == offset_linear_whitespace(NULL, 3));
    testrun(fold == offset_linear_whitespace(fold, 0));
    testrun(fold == offset_linear_whitespace(fold, 2));
    testrun(fold + 3 == offset_linear_whitespace(fold, 3));
    testrun(fold + 3 == offset_linear_whitespace(fold, 4));
    testrun(tab + 3 == offset_linear_whitespace(tab, 4));
    testrun(none == offset_linear_whitespace(none, 4));

    /* a fold is part of some text only with the whitespace behind it */

    testrun(is_text((const uint8_t *)"a\r\n b", 5));
    testrun(is_text((const uint8_t *)"a\r\n\tb\r\n c", 9));
    testrun(is_text((const uint8_t *)"\r\n ", 3));
    testrun(is_text((const uint8_t *)"", 0));
    testrun(is_text((const uint8_t *)" \t ", 3));
    testrun(!is_text((const uint8_t *)"a\r\nb", 4));
    testrun(!is_text((const uint8_t *)"a\r\n", 3));
    testrun(!is_text((const uint8_t *)"\r\n", 2));
    testrun(!is_text((const uint8_t *)"a\r", 2));
    testrun(!is_text((const uint8_t *)"a\nb", 3));
    testrun(!is_text((const uint8_t *)"a\x7f", 2));

    // the fold is not complete within the length
    testrun(!is_text((const uint8_t *)"a\r\n b", 3));
    testrun(is_text((const uint8_t *)"a\r\n b", 4));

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

    testrun_test(test_ov_sip_i_is_whitespace);
    testrun_test(test_ov_sip_i_skip_whitespace);
    testrun_test(test_ov_sip_i_is_token_string);
    testrun_test(test_ov_sip_i_is_reason_phrase);
    testrun_test(test_ov_sip_i_is_field_content);
    testrun_test(test_ov_sip_header_get);
    testrun_test(test_linear_whitespace);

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
