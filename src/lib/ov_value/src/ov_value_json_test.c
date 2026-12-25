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
        @file           ov_value_json_test.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          Every JSON input of the ov_json tests, checked with the
                        ov_value JSON codec.

                        The table was generated from the inputs the ov_json
                        test binaries passed to ov_json_match,
                        ov_json_match_first, ov_json_match_string/array/object,
                        ov_json_validate_string, ov_json_number_length,
                        ov_json_string_unescape and ov_json_parser_decode.
                        Each input is checked as one complete document:
                        valid inputs must decode to the same value ov_json
                        decoded (expect), which is the compact ov_json
                        encoding of that value, and survive an
                        encode/decode round trip.

                        Where ov_value deliberately differs from ov_json, the
                        entry carries a note.

        ------------------------------------------------------------------------
*/
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#define block_size malloc_size
#else
#include <malloc.h>
#define block_size malloc_usable_size
#endif

/* Each block ov_value_json.c frees itself: whether the secret is in it */
static const char SECRET[] = "S3cretPassw0rd";
static size_t g_secrets_freed = 0;

static void checked_free(void *block) {

    const size_t length = sizeof(SECRET) - 1;
    const size_t size = block ? block_size(block) : 0;

    for (size_t i = 0; i + length <= size; i++) {
        if (0 == memcmp((const char *)block + i, SECRET, length)) {
            ++g_secrets_freed;
            break;
        }
    }

    free(block);
}

#include "ov_value_internal.h" // (it must not see the macro)

#define free(block) checked_free(block)
#include "ov_value_json.c"
#undef free

#include <math.h>
#include <ov_test/testrun.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *origin; /* ov_json test binary and function */
    size_t length;
    const char *input;
    bool valid;
    const char *expect; /* ov_json value of a valid input, compact JSON */
    const char *note;   /* reason ov_value differs from ov_json */

} json_case;

static const json_case ov_json_cases[] = {

    /* ov_config_log_test.c */
    {"ov_config_log:parser_decode", 53,
     "{\"format\" : \"json\",\"level\" : \"info\",\"systemd\" : true}",
     true, "{\"format\":\"json\",\"level\":\"info\",\"systemd\":true}", NULL},
    {"ov_config_log:parser_decode", 103,
     "{\"file\" : \"/tmp/ov_config_log/output_from_string\",\"format\""
     " : \"json\",\"level\" : \"info\",\"systemd\" : false}",
     true, "{\"file\":\"/tmp/ov_config_log/output_from_string\",\"format\":"
        "\"json\",\"level\":\"info\",\"systemd\":false}", NULL},
    {"ov_config_log:parser_decode", 114,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/output_from_string.r"
     "\"},\"format\" : \"json\",\"level\" : \"info\",\"systemd\" : fal"
     "se}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/output_from_string.r\"}"
        ",\"format\":\"json\",\"level\":\"info\",\"systemd\":false}", NULL},
    {"ov_config_log:parser_decode", 153,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/output_from_string.s"
     "\",\"messages_per_file\": 7,\"num_files\" : 3},\"format\" : \"js"
     "on\",\"level\" : \"info\",\"systemd\" : false}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/output_from_string.s\","
        "\"messages_per_file\":7,\"num_files\":3},\"format\":\"json\",\"l"
        "evel\":\"info\",\"systemd\":false}", NULL},
    {"ov_config_log:parser_decode", 153,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/output_from_string.t"
     "\",\"messages_per_file\": 7,\"num_files\" : 3},\"format\" : \"js"
     "on\",\"level\" : \"info\",\"systemd\" : false}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/output_from_string.t\","
        "\"messages_per_file\":7,\"num_files\":3},\"format\":\"json\",\"l"
        "evel\":\"info\",\"systemd\":false}", NULL},
    {"ov_config_log:parser_decode", 56,
     "{\"format\" : \"json\",\"level\" : \"info\",\"systemd\" : \"fals"
     "e\"}",
     true, "{\"format\":\"json\",\"level\":\"info\",\"systemd\":\"false\"}", NULL},
    {"ov_config_log:parser_decode", 112,
     "{\"level\" : \"info\",\"systemd\" : \"false\",\"custom\" : {\"aa"
     "a\" : {\"file\" : \"/tmp/ov_config_log/aaa\",\"level\" : \"info"
     "\"}}}",
     true, "{\"custom\":{\"aaa\":{\"file\":\"/tmp/ov_config_log/aaa\",\"leve"
        "l\":\"info\"}},\"level\":\"info\",\"systemd\":\"false\"}", NULL},
    {"ov_config_log:parser_decode", 207,
     "{\"level\" : \"info\",\"systemd\" : \"false\",\"custom\" : {\"aa"
     "a\" : {\"file\" : \"/tmp/ov_config_log/aaa\",\"level\" : \"info"
     "\"},\"ov_config_log_test.c\" : {\"file\" : \"/tmp/ov_config_log/"
     "ov_config_log_test_c\",\"level\" : \"info\"}}}",
     true, "{\"custom\":{\"aaa\":{\"file\":\"/tmp/ov_config_log/aaa\",\"leve"
        "l\":\"info\"},\"ov_config_log_test.c\":{\"file\":\"/tmp/ov_confi"
        "g_log/ov_config_log_test_c\",\"level\":\"info\"}},\"level\":\"in"
        "fo\",\"systemd\":\"false\"}", NULL},
    {"ov_config_log:parser_decode", 354,
     "{\"level\" : \"info\",\"systemd\" : \"false\",\"custom\" : {\"aa"
     "a\" : {\"file\" : \"/tmp/ov_config_log/aaa\",\"level\" : \"info"
     "\"},\"ov_config_log_test.c\" : {\"file\" : \"/tmp/ov_config_log/"
     "ov_config_log_test_c\",\"level\" : \"warning\",\"systemd\" : tru"
     "e,\"functions\" : {\"lets_log_something\" : {\"file\" : \"/tmp/o"
     "v_config_log/lets_log_something\",\"level\" : \"warning\",\"syst"
     "emd\" : true}}}}}",
     true, "{\"custom\":{\"aaa\":{\"file\":\"/tmp/ov_config_log/aaa\",\"leve"
        "l\":\"info\"},\"ov_config_log_test.c\":{\"file\":\"/tmp/ov_confi"
        "g_log/ov_config_log_test_c\",\"functions\":{\"lets_log_something"
        "\":{\"file\":\"/tmp/ov_config_log/lets_log_something\",\"level\""
        ":\"warning\",\"systemd\":true}},\"level\":\"warning\",\"systemd"
        "\":true}},\"level\":\"info\",\"systemd\":\"false\"}", NULL},
    {"ov_config_log:parser_decode", 393,
     "{\"level\" : \"info\",\"systemd\" : \"false\",\"custom\" : {\"aa"
     "a\" : {\"file\" : \"/tmp/ov_config_log/aaa\",\"level\" : \"info"
     "\"},\"ov_config_log_test.c\" : {\"file\" : \"/tmp/ov_config_log/"
     "ov_config_log_test_c\",\"level\" : \"warning\",\"systemd\" : tru"
     "e,\"functions\" : {\"lets_log_something\" : {\"file\" : \"/tmp/o"
     "v_config_log/lets_log_something\",\"messages_per_file\": 3,\"num"
     "_files\" : 3,\"level\" : \"warning\",\"systemd\" : true}}}}}",
     true, "{\"custom\":{\"aaa\":{\"file\":\"/tmp/ov_config_log/aaa\",\"leve"
        "l\":\"info\"},\"ov_config_log_test.c\":{\"file\":\"/tmp/ov_confi"
        "g_log/ov_config_log_test_c\",\"functions\":{\"lets_log_something"
        "\":{\"file\":\"/tmp/ov_config_log/lets_log_something\",\"level\""
        ":\"warning\",\"messages_per_file\":3,\"num_files\":3,\"systemd\""
        ":true}},\"level\":\"warning\",\"systemd\":true}},\"level\":\"inf"
        "o\",\"systemd\":\"false\"}", NULL},
    {"ov_config_log:parser_decode", 77,
     "{\"level\" : \"info\",\"systemd\" : \"false\",\"file\" : \"/tmp/"
     "ov_config_log/we_exist\"}",
     true, "{\"file\":\"/tmp/ov_config_log/we_exist\",\"level\":\"info\",\"s"
        "ystemd\":\"false\"}", NULL},
    {"ov_config_log:parser_decode", 102,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\",\"messages_p"
     "er_file\":10,\"num_files\":3},\"format\" : \"json\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\",\"messages_per"
        "_file\":10,\"num_files\":3},\"format\":\"json\"}", NULL},
    {"ov_config_log:parser_decode", 80,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\",\"num_files"
     "\":-5},\"format\" : \"json\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\",\"num_files\":"
        "-5},\"format\":\"json\"}", NULL},
    {"ov_config_log:parser_decode", 88,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\",\"messages_p"
     "er_file\":-1},\"format\" : \"json\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\",\"messages_per"
        "_file\":-1},\"format\":\"json\"}", NULL},
    {"ov_config_log:parser_decode", 89,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\",\"messages_p"
     "er_file\":1.5},\"format\" : \"json\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\",\"messages_per"
        "_file\":1.5},\"format\":\"json\"}", NULL},
    {"ov_config_log:parser_decode", 82,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\",\"num_files"
     "\":1e30},\"format\" : \"json\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\",\"num_files\":"
        "1e+30},\"format\":\"json\"}", NULL},
    {"ov_config_log:parser_decode", 79,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\",\"num_files"
     "\":0},\"format\" : \"json\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\",\"num_files\":"
        "0},\"format\":\"json\"}", NULL},
    {"ov_config_log:parser_decode", 66,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\"},\"format\" "
     ": \"jsonx\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\"},\"format\":\""
        "jsonx\"}", NULL},
    {"ov_config_log:parser_decode", 65,
     "{\"file\" : {\"file\":\"/tmp/ov_config_log/limits\"},\"format\" "
     ": \"text\"}",
     true, "{\"file\":{\"file\":\"/tmp/ov_config_log/limits\"},\"format\":\""
        "text\"}", NULL},

    /* ov_json_grammar_test.c */
    {"ov_json_grammar:validate_string", 2,
     "\"\"",
     true, "\"\"", NULL},
    {"ov_json_grammar:validate_string", 4,
     "test",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 4,
     "\"es\"",
     true, "\"es\"", NULL},
    {"ov_json_grammar:validate_string", 4,
     "\"\"s\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 2,
     "\"a",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 3,
     "\"a\\",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 4,
     "\"a\\\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 5,
     "\"a\\\"d",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 6,
     "\"a\\\"de",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 7,
     "\"a\\\"def",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\\"def\"",
     true, "\"a\\\"def\"", NULL},
    {"ov_json_grammar:validate_string", 3,
     "\"ab",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 4,
     "\"ab\"",
     true, "\"ab\"", NULL},
    {"ov_json_grammar:validate_string", 5,
     "\"ab\"d",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 6,
     "\"ab\"de",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 7,
     "\"ab\"def",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"ab\"def\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\\\def\"",
     true, "\"a\\\\def\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"ab\\def\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\/def\"",
     true, "\"a/def\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"ab/def\"",
     true, "\"ab/def\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\bdef\"",
     true, "\"a\\bdef\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\fdef\"",
     true, "\"a\\fdef\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\ndef\"",
     true, "\"a\\ndef\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\rdef\"",
     true, "\"a\\rdef\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\tdef\"",
     true, "\"a\\tdef\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"a\\udef\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 9,
     "\"a\\udefg\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 9,
     "\"a\\udefA\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 9,
     "\"a\\u00eA\"",
     true, "\"a\303\252\"", NULL},
    {"ov_json_grammar:validate_string", 4,
     "\"a\\t",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 5,
     "\"a\\t\"",
     true, "\"a\\t\"", NULL},
    {"ov_json_grammar:validate_string", 9,
     "\"a\000\000\000\000\000\000\"",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 6,
     "\"test\"",
     true, "\"test\"", NULL},
    {"ov_json_grammar:match_string", 5,
     "\"test",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 10,
     "\"12345678\"",
     true, "\"12345678\"", NULL},
    {"ov_json_grammar:match_string", 18,
     "    \"12345678\"    ",
     true, "\"12345678\"", NULL},
    {"ov_json_grammar:match_string", 18,
     " \n\t\r\"12345678\"    ",
     true, "\"12345678\"", NULL},
    {"ov_json_grammar:match_string", 16,
     " \013\"12345678\"    ",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 6,
     "\"a \n \"",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 4,
     "    ",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 5,
     "  \"  ",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 6,
     "  \"\"  ",
     true, "\"\"", NULL},
    {"ov_json_grammar:match_string", 7,
     "  \" \"  ",
     true, "\" \"", NULL},
    {"ov_json_grammar:match_string", 4,
     " \"\377\"",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 10,
     " \"e\\u\000\000\302\277\"",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 10,
     " \"e\\u00e4\"",
     true, "\"e\303\244\"", NULL},
    {"ov_json_grammar:match_string", 10,
     " \"e\\u\000\301\302\277\"",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 252,
     "\"Ad reprehenderit amet ullamco quis. Dolore et ad officia non m"
     "agna  excepteur laborum.Consectetur in do ullamco duis sunt ipsu"
     "m velit ea tempor.In est quis enim ex quis fugiat enim nisi labo"
     "re.Qui eu nostrud enim proident ut ullamco nisi aute in.\\r\\n\"",
     true, "\"Ad reprehenderit amet ullamco quis. Dolore et ad officia non m"
        "agna  excepteur laborum.Consectetur in do ullamco duis sunt ipsu"
        "m velit ea tempor.In est quis enim ex quis fugiat enim nisi labo"
        "re.Qui eu nostrud enim proident ut ullamco nisi aute in.\\r\\n\"", NULL},
    {"ov_json_grammar:match_array", 10,
     "[]\000\000\000\000\000\000\000\000",
     false, NULL, "ov_json accepts trailing NUL bytes, RFC 8259 does not"},
    {"ov_json_grammar:match_array", 1,
     "[",
     false, NULL, NULL},
    {"ov_json_grammar:match_array", 2,
     "[]",
     true, "[]", NULL},
    {"ov_json_grammar:match_array", 3,
     "[1]",
     true, "[1]", NULL},
    {"ov_json_grammar:match_array", 8,
     " \n\t\r [1]",
     true, "[1]", NULL},
    {"ov_json_grammar:match_array", 4,
     "[[]]",
     true, "[[]]", NULL},
    {"ov_json_grammar:match_array", 18,
     "[[[[[[[[[]]]]]]]]]",
     true, "[[[[[[[[[]]]]]]]]]", NULL},
    {"ov_json_grammar:match_array", 28,
     "[\"abc\",[1,[2,[3,4,5]]],true]",
     true, "[\"abc\",[1,[2,[3,4,5]]],true]", NULL},
    {"ov_json_grammar:match_array", 20,
     "[not a valid string]",
     false, NULL, NULL},
    {"ov_json_grammar:match_array", 3,
     "[[]",
     false, NULL, NULL},
    {"ov_json_grammar:match_array", 6,
     "[1[2][",
     false, NULL, NULL},
    {"ov_json_grammar:match_array", 12,
     "[\"valid\"],[]",
     false, NULL, NULL},
    {"ov_json_grammar:match_array", 27,
     "[\"abc\",[1,[2,[3,4,5]],true]",
     false, NULL, NULL},
    {"ov_json_grammar:match_array", 2,
     "1]",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 10,
     "{}\000\000\000\000\000\000\000\000",
     false, NULL, "ov_json accepts trailing NUL bytes, RFC 8259 does not"},
    {"ov_json_grammar:match_object", 1,
     "{",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 2,
     "{}",
     true, "{}", NULL},
    {"ov_json_grammar:match_object", 3,
     "{1}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 8,
     " \n\t\r {1}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 4,
     "{{}}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 18,
     "{{{{{{{{{}}}}}}}}}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 28,
     "{\"abc\":{1,{2,{3,4,5}}},true}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 20,
     "{not a valid string}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 3,
     "{{]",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 7,
     "{1:{2}{",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 12,
     "{\"valid\":1},",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 27,
     "{\"abc\":{1,{2,{3,4,5}},true}",
     false, NULL, NULL},
    {"ov_json_grammar:match_object", 2,
     "1}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 1,
     "\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "[n",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[nu",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[nul",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[null",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[null]",
     true, "[null]", NULL},
    {"ov_json_grammar:match", 3,
     "[nU",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "[t",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[tr",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[tru",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[true",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[true]",
     true, "[true]", NULL},
    {"ov_json_grammar:match", 4,
     "[trU",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "[f",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[fa",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[fal",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[fals",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[false",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "[false]",
     true, "[false]", NULL},
    {"ov_json_grammar:match", 3,
     "[fA",
     false, NULL, NULL},
    {"ov_json_grammar:match", 1,
     "n",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "nu",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "nul",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "null",
     true, "null", NULL},
    {"ov_json_grammar:match", 5,
     "null\000",
     false, NULL, "ov_json accepts trailing NUL bytes, RFC 8259 does not"},
    {"ov_json_grammar:match", 3,
     "{}{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "{}{}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "{}{}{}{}{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[][",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[][]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 42,
     " \n\t\r[ \n\t\rnull \n\t\r ,  \n\t\r true  \n\t\r ] \n\t\r [",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "\"a\"",
     true, "\"a\"", NULL},
    {"ov_json_grammar:match", 2,
     "[\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[\"a",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[\"a\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[\"a\"]",
     true, "[\"a\"]", NULL},
    {"ov_json_grammar:match", 1,
     "1",
     true, "1", NULL},
    {"ov_json_grammar:match", 2,
     "12",
     true, "12", NULL},
    {"ov_json_grammar:match", 3,
     "123",
     true, "123", NULL},
    {"ov_json_grammar:match", 2,
     "[1",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[12",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[123",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[123]",
     true, "[123]", NULL},
    {"ov_json_grammar:match", 10,
     "[-1,123e5]",
     true, "[-1,12300000]", NULL},
    {"ov_json_grammar:match", 9,
     "[-1,123e]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "-1,123e",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "-1,123e ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "-1,123E ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "{\"key\":1}",
     true, "{\"key\":1}", NULL},
    {"ov_json_grammar:match", 54,
     " \n\t\r{ \n\t\r\"key\" \n\t\r: \n\t\r1 \n\t\r,  \n\t\r\"2\"\n\t"
     "\r\n:\n\t\r\n2\n\t\r\n}\r\n",
     true, "{\"2\":2,\"key\":1}", NULL},
    {"ov_json_grammar:match", 2,
     "{\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "{\"1",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "{\"1\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "{\"1\":",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "{\"1\":1",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "{\"1\":1,",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "{\"1\":1,\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "{\"1\":1,\"2",
     false, NULL, NULL},
    {"ov_json_grammar:match", 10,
     "{\"1\":1,\"2\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 11,
     "{\"1\":1,\"2\":",
     false, NULL, NULL},
    {"ov_json_grammar:match", 12,
     "{\"1\":1,\"2\":2",
     false, NULL, NULL},
    {"ov_json_grammar:match", 13,
     "{\"1\":1,\"2\":2}",
     true, "{\"1\":1,\"2\":2}", NULL},
    {"ov_json_grammar:match", 14,
     "{\"1\":1,\"2\":2}\r",
     true, "{\"1\":1,\"2\":2}", NULL},
    {"ov_json_grammar:match", 12,
     "{\"1\":1,\"2\":{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 13,
     "{\"1\":1,\"2\":{\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 14,
     "{\"1\":1,\"2\":{\"x",
     false, NULL, NULL},
    {"ov_json_grammar:match", 15,
     "{\"1\":1,\"2\":{\"x\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 16,
     "{\"1\":1,\"2\":{\"x\":",
     false, NULL, NULL},
    {"ov_json_grammar:match", 17,
     "{\"1\":1,\"2\":{\"x\":[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 18,
     "{\"1\":1,\"2\":{\"x\":[{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 19,
     "{\"1\":1,\"2\":{\"x\":[{}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 20,
     "{\"1\":1,\"2\":{\"x\":[{},",
     false, NULL, NULL},
    {"ov_json_grammar:match", 21,
     "{\"1\":1,\"2\":{\"x\":[{},{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 22,
     "{\"1\":1,\"2\":{\"x\":[{},{}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 23,
     "{\"1\":1,\"2\":{\"x\":[{},{},",
     false, NULL, NULL},
    {"ov_json_grammar:match", 24,
     "{\"1\":1,\"2\":{\"x\":[{},{},{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 25,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 26,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 27,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 28,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]},",
     false, NULL, NULL},
    {"ov_json_grammar:match", 29,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 30,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 31,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3",
     false, NULL, NULL},
    {"ov_json_grammar:match", 32,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 33,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\":",
     false, NULL, NULL},
    {"ov_json_grammar:match", 34,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\": ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 35,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\": {",
     false, NULL, NULL},
    {"ov_json_grammar:match", 36,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\": {}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 37,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\": {}}",
     true, "{\"1\":1,\"2\":{\"x\":[{},{},{}]},\"3\":{}}", NULL},
    {"ov_json_grammar:match", 38,
     "{\"1\":1,\"2\":{\"x\":[{},{},{}]}, \"3\": {}}\r",
     true, "{\"1\":1,\"2\":{\"x\":[{},{},{}]},\"3\":{}}", NULL},
    {"ov_json_grammar:match", 22,
     "{\"1\":1,\"2\":{\"x\":[{},{[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 23,
     "{\"1\":1,\"2\":{\"x\":[{},{[]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 24,
     "{\"1\":1,\"2\":{\"x\":[{},{[]}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 25,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},",
     false, NULL, NULL},
    {"ov_json_grammar:match", 26,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 27,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 28,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 29,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 30,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]},",
     false, NULL, NULL},
    {"ov_json_grammar:match", 31,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 32,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 33,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3",
     false, NULL, NULL},
    {"ov_json_grammar:match", 34,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 35,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\":",
     false, NULL, NULL},
    {"ov_json_grammar:match", 36,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\": ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 37,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\": {",
     false, NULL, NULL},
    {"ov_json_grammar:match", 38,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\": {}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 39,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\": {}}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 40,
     "{\"1\":1,\"2\":{\"x\":[{},{[]},{}]}, \"3\": {}}\r",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "\"b",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "\"b\377",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "\"b\377\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 1,
     "-",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "-1",
     true, "-1", NULL},
    {"ov_json_grammar:match", 3,
     "-1e",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "-1e ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[1,",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[1,]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[1,]\000",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "1 2 3",
     false, NULL, NULL},
    {"ov_json_grammar:match", 257,
     "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
     "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
     "0]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
     "]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
     "]",
     true, "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
        "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
        "0]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
        "]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
        "]", NULL},
    {"ov_json_grammar:match", 259,
     "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
     "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
     "[0]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
     "]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
     "]]]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 769,
     "{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":0}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}"
     "}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}"
     "}}}}}}}}}}}}}}",
     true, "{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
        "\"a\":{\"a\":0}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}"
        "}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}"
        "}}}}}}}}}}}}}}", NULL},
    {"ov_json_grammar:match", 775,
     "{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{"
     "\"a\":{\"a\":{\"a\":0}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}"
     "}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}}"
     "}}}}}}}}}}}}}}}}}}}}}}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 513,
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "0}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}"
     "]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}"
     "]",
     true, "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
        "0}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}"
        "]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}"
        "]", NULL},
    {"ov_json_grammar:match", 515,
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":[{\"a\":"
     "[0]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}"
     "]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}]}"
     "]}]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 33,
     "[[[1],[2]],{\"a\":[3],\"b\":{\"c\":4}}]",
     true, "[[[1],[2]],{\"a\":[3],\"b\":{\"c\":4}}]", NULL},
    {"ov_json_grammar:match", 9,
     "{\"a\":\"}\"}",
     true, "{\"a\":\"}\"}", NULL},
    {"ov_json_grammar:match", 5,
     "[\"]\"]",
     true, "[\"]\"]", NULL},
    {"ov_json_grammar:match", 9,
     "{\"a\":\"{\"}",
     true, "{\"a\":\"{\"}", NULL},
    {"ov_json_grammar:match", 5,
     "[\"[\"]",
     true, "[\"[\"]", NULL},
    {"ov_json_grammar:match", 21,
     "{\"k\":\"[x]\",\"l\":[\"}\"]}",
     true, "{\"k\":\"[x]\",\"l\":[\"}\"]}", NULL},
    {"ov_json_grammar:match", 15,
     "[{\"a\":\"]\"},\"}\"]",
     true, "[{\"a\":\"]\"},\"}\"]", NULL},
    {"ov_json_grammar:match", 7,
     "[\"a\\\\\"]",
     true, "[\"a\\\\\"]", NULL},
    {"ov_json_grammar:match", 7,
     "[\"\\\"]\"]",
     true, "[\"\\\"]\"]", NULL},
    {"ov_json_grammar:match", 11,
     "{\"a\\\\\":\"b\"}",
     true, "{\"a\\\\\":\"b\"}", NULL},
    {"ov_json_grammar:match", 13,
     "{\"a\":\"\\\\\\\"}\"}",
     true, "{\"a\":\"\\\\\\\"}\"}", NULL},
    {"ov_json_grammar:match", 3,
     "[\"]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "{\"a\":\"}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[\"a\\\"]",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 6,
     "\"a\\\\\" ",
     true, "\"a\\\\\"", NULL},
    {"ov_json_grammar:match", 4,
     "[1,2",
     false, NULL, NULL},
    {"ov_json_grammar:match", 1,
     " ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[1, ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "{\"a\": ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[1 ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "1.",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "1e",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "1e+",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[1.5e3",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "{\"a\":1 ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "  \t\r\n",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "{\"a\":-1.",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "[0",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[\"a\" ",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 2,
     "  ",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 3,
     " \t\n",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 2,
     " [",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 2,
     " {",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 2,
     " \"",
     false, NULL, NULL},
    {"ov_json_grammar:match_string", 4,
     " \"\" ",
     true, "\"\"", NULL},
    {"ov_json_grammar:number_length", 1,
     "0",
     true, "0", NULL},
    {"ov_json_grammar:number_length", 2,
     "-0",
     true, "0", NULL},
    {"ov_json_grammar:number_length", 4,
     "-123",
     true, "-123", NULL},
    {"ov_json_grammar:number_length", 3,
     "1.5",
     true, "1.5", NULL},
    {"ov_json_grammar:number_length", 4,
     "0.25",
     true, "0.25", NULL},
    {"ov_json_grammar:number_length", 3,
     "1e5",
     true, "100000", NULL},
    {"ov_json_grammar:number_length", 4,
     "1E+5",
     true, "100000", NULL},
    {"ov_json_grammar:number_length", 7,
     "1.5e-10",
     true, "1.5e-10", NULL},
    {"ov_json_grammar:number_length", 3,
     "12,",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "12]",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "12 ",
     true, "12", NULL},
    {"ov_json_grammar:number_length", 4,
     "1.5}",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 2,
     "01",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 4,
     "1e5x",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "1E-",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 1,
     "x",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 2,
     "+1",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 2,
     ".5",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "-.5",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "1.x",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "1ex",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 4,
     "1e+x",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 2,
     "-x",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "inf",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 4,
     "-inf",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "nan",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 4,
     "-nan",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 4,
     "0x10",
     false, NULL, NULL},
    {"ov_json_grammar:number_length", 3,
     "1. ",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[0x10]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[-inf]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[-nan]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[01]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[1.]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[-.5]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[+1]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[1e]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "true",
     true, "true", NULL},
    {"ov_json_grammar:match", 5,
     "false",
     true, "false", NULL},
    {"ov_json_grammar:match", 6,
     "-1.5e3",
     true, "-1500", NULL},
    {"ov_json_grammar:match", 5,
     "\"abc\"",
     true, "\"abc\"", NULL},
    {"ov_json_grammar:match", 8,
     " [1, 2] ",
     true, "[1,2]", NULL},
    {"ov_json_grammar:match", 15,
     "\n{\"a\":[true]}\r\n",
     true, "{\"a\":[true]}", NULL},
    {"ov_json_grammar:match", 4,
     " 12 ",
     true, "12", NULL},
    {"ov_json_grammar:match", 10,
     "[\"a\",null]",
     true, "[\"a\",null]", NULL},
    {"ov_json_grammar:match", 5,
     "\t\"x\" ",
     true, "\"x\"", NULL},
    {"ov_json_grammar:match", 1,
     "t",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "tru",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "fals",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "\"abc",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "\"abc\\\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     " nul",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[\"ab",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "{\"a",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "{\"a\":fal",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "{\"a\":1",
     false, NULL, NULL},
    {"ov_json_grammar:match", 2,
     "[[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "{\"a\":{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "{\"a\":[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     " \r\n\t",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "1 2",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[] []",
     false, NULL, NULL},
    {"ov_json_grammar:match", 10,
     "true false",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "{} 1",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "\"a\"\"b\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "1 \"a\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 12,
     "{\"a\":1}{\"b\":",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "12 tru",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "{\"a\":1[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "{\"a\":1{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[1[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 3,
     "[1{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 5,
     "[[1]{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 4,
     "[[1]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "{\"a\":[1][",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "{\"a\":[1]",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "{\"a\":{}{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 7,
     "{\"a\":{}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "[{\"a\":1}[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "[{\"a\":1}",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "{\"a\":\"b\"[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 8,
     "{\"a\":\"b\"",
     false, NULL, NULL},
    {"ov_json_grammar:match", 6,
     "[true[",
     false, NULL, NULL},
    {"ov_json_grammar:match", 10,
     "{\"a\":null{",
     false, NULL, NULL},
    {"ov_json_grammar:match", 9,
     "{\"a\":null",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\u0000\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\uD800\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\uDBFF\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\uDC00\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\uDFFF\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 14,
     "\"\\uDC00\\uD800\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 14,
     "\"\\uD800\\u0041\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 11,
     "\"\\uD800abc\"",
     false, NULL, NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\u0001\"",
     true, "\"\\u0001\"", NULL},
    {"ov_json_grammar:validate_string", 8,
     "\"\\u0041\"",
     true, "\"A\"", NULL},
    {"ov_json_grammar:validate_string", 14,
     "\"\\uD83D\\uDE00\"",
     true, "\"\360\237\230\200\"", NULL},
    {"ov_json_grammar:validate_string", 16,
     "\"a\\uD834\\uDD1Eb\"",
     true, "\"a\360\235\204\236b\"", NULL},

    /* ov_json_io_buffer_test.c */
    {"ov_json_io_buffer:match", 7,
     "{\"key\":",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 12,
     "{\"key\":\"val\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 21,
     "{\"key\":\"val\"}{\"next\":",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 13,
     "{\"key\":\"val\"}",
     true, "{\"key\":\"val\"}", NULL},
    {"ov_json_io_buffer:match_first", 8,
     "{\"next\":",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 40,
     "{\"next\":invalid content in terms of json",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 32,
     "invalid content in terms of json",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 2,
     "{:",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 20,
     "[\"some valid array\"]",
     true, "[\"some valid array\"]", NULL},
    {"ov_json_io_buffer:match", 24,
     "[\"some incomplete array ",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 19,
     "\"some valid string\"",
     true, "\"some valid string\"", NULL},
    {"ov_json_io_buffer:match", 23,
     "\"some incomplete string",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 2,
     "tr",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 3,
     "fal",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 24,
     "{\"some incomplete object",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 13,
     "{\"key\":\"1\"} {",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 11,
     "{\"key\":\"1\"}",
     true, "{\"key\":\"1\"}", NULL},
    {"ov_json_io_buffer:match", 17,
     "{\"key\":\"1\"} {    ",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 5,
     "{    ",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 18,
     "{\"key\":\"1\"} {   : ",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 14,
     "{\"key\":\"1\"} {[",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 40,
     "{} {\"key\":\"1\"} {\"key\":\"2\"} {\"key\":\"3\"} {",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 37,
     "{\"key\":\"1\"} {\"key\":\"2\"} {\"key\":\"3\"} {",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 25,
     "{\"key\":\"2\"} {\"key\":\"3\"} {",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 11,
     "{\"key\":\"2\"}",
     true, "{\"key\":\"2\"}", NULL},
    {"ov_json_io_buffer:match_first", 13,
     "{\"key\":\"3\"} {",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 11,
     "{\"key\":\"3\"}",
     true, "{\"key\":\"3\"}", NULL},
    {"ov_json_io_buffer:match", 9,
     "null null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 9,
     "true true",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 11,
     "false false",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 27,
     "false true false true false",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 21,
     "true false true false",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 16,
     "false true false",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 26,
     "false true false true null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 20,
     "true false true null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 15,
     "false true null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 9,
     "true null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 15,
     "null true false",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 30,
     "{} [] \"string\" true false null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 27,
     "[] \"string\" true false null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 24,
     "\"string\" true false null",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 8,
     "\"string\"",
     true, "\"string\"", NULL},
    {"ov_json_io_buffer:match_first", 15,
     "true false null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 10,
     "false null",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 25,
     "{}[]\"string\"truefalsenull",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 23,
     "[]\"string\"truefalsenull",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 21,
     "\"string\"truefalsenull",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 13,
     "truefalsenull",
     false, NULL, NULL},
    {"ov_json_io_buffer:match_first", 9,
     "falsenull",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 4,
     "{} {",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 7,
     "{} {}{}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 6,
     "{}{}{}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 8,
     "{\"a\":1}\n",
     true, "{\"a\":1}", NULL},
    {"ov_json_io_buffer:parser_decode", 7,
     "{\"a\":1}",
     true, "{\"a\":1}", NULL},
    {"ov_json_io_buffer:match", 11,
     "{\"b\":2}\r\n \t",
     true, "{\"b\":2}", NULL},
    {"ov_json_io_buffer:parser_decode", 7,
     "{\"b\":2}",
     true, "{\"b\":2}", NULL},
    {"ov_json_io_buffer:match", 21,
     "{\"c\":3}\n\n{\"d\":4}\n{\"e\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 7,
     "{\"c\":3}",
     true, "{\"c\":3}", NULL},
    {"ov_json_io_buffer:match_first", 12,
     "{\"d\":4}\n{\"e\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 7,
     "{\"d\":4}",
     true, "{\"d\":4}", NULL},
    {"ov_json_io_buffer:match_first", 4,
     "{\"e\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 8,
     "{\"e\" : \n",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 12,
     "{\"e\" : \n5 }\n",
     true, "{\"e\":5}", NULL},
    {"ov_json_io_buffer:parser_decode", 11,
     "{\"e\" : \n5 }",
     true, "{\"e\":5}", NULL},
    {"ov_json_io_buffer:match", 1,
     "}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 5,
     "{\"key",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 11,
     "{\"key\":\"val",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 21,
     "{\"key\":\"value\",\"b\":tr",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 30,
     "{\"key\":\"value\",\"b\":true,\"c\":[1",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 34,
     "{\"key\":\"value\",\"b\":true,\"c\":[12,nu",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 37,
     "{\"key\":\"value\",\"b\":true,\"c\":[12,null]",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 42,
     "{\"key\":\"value\",\"b\":true,\"c\":[12,null]}{\"d\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 38,
     "{\"key\":\"value\",\"b\":true,\"c\":[12,null]}",
     true, "{\"b\":true,\"c\":[12,null],\"key\":\"value\"}", NULL},
    {"ov_json_io_buffer:match_first", 4,
     "{\"d\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 7,
     "{\"d\":1}",
     true, "{\"d\":1}", NULL},
    {"ov_json_io_buffer:match", 6,
     "{\"k\":\"",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 38,
     "{\"k\":\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 70,
     "{\"k\":\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxx",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 7,
     "{\"k\":1}",
     true, "{\"k\":1}", NULL},
    {"ov_json_io_buffer:match", 26,
     "{\"k\":\"0123456789\"}{\"k\":2}\n",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 18,
     "{\"k\":\"0123456789\"}",
     true, "{\"k\":\"0123456789\"}", NULL},
    {"ov_json_io_buffer:match_first", 8,
     "{\"k\":2}\n",
     true, "{\"k\":2}", NULL},
    {"ov_json_io_buffer:parser_decode", 7,
     "{\"k\":2}",
     true, "{\"k\":2}", NULL},
    {"ov_json_io_buffer:match", 14,
     "{\"a\":2}{\"a\":3}",
     false, NULL, NULL},
    {"ov_json_io_buffer:parser_decode", 7,
     "{\"a\":2}",
     true, "{\"a\":2}", NULL},
    {"ov_json_io_buffer:match", 13,
     "{\"a\":1,\"a\":2}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 11,
     "{\"x\":1e999}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 14,
     "{\"x\":\"\\uD800\"}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 14,
     "{\"x\":\"\\u0000\"}",
     false, NULL, NULL},
    {"ov_json_io_buffer:match", 11,
     "{\"ok\":true}",
     true, "{\"ok\":true}", NULL},

    /* ov_json_parser_test.c */
    {"ov_json_parser:parser_decode", 25,
     "\n{\"3\":{},\"2\":[],\"1\":{}}\r\n",
     true, "{\"1\":{},\"2\":[],\"3\":{}}", NULL},
    {"ov_json_parser:parser_decode", 23,
     "{\"3\":{},\"2\":[],\"1\":{}}\n",
     true, "{\"1\":{},\"2\":[],\"3\":{}}", NULL},
    {"ov_json_parser:parser_decode", 100,
     "{}\000test_ov_json_parser_calculate\0001\000{\"1\":1}\000{\n\t\""
     "1\":1\n}\000null\000true\000false\000\"abc\"\000[]\000[1,2,3]"
     "\000[\n\t1,\n\t2,\n\t3\n",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " {}\000{} \000 {} \000\r\n\t {} \000{\"key\":1}\000 []\000[] "
     "\000 [] \000\r\n\t [] \000[1]\000\"1\"\000 \"1\"\000\"1\" \000 "
     "\"1\" \000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "{} \000 {} \000\r\n\t {} \000{\"key\":1}\000 []\000[] \000 [] "
     "\000\r\n\t [] \000[1]\000\"1\"\000 \"1\"\000\"1\" \000 \"1\" "
     "\000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000\r\n\t ",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " {} \000\r\n\t {} \000{\"key\":1}\000 []\000[] \000 [] \000\r\n"
     "\t [] \000[1]\000\"1\"\000 \"1\"\000\"1\" \000 \"1\" \000\r\n\t "
     "\"1\"\0001,\000 1,\0001, \000 1, \000\r\n\t 1,\0001",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "\r\n\t {} \000{\"key\":1}\000 []\000[] \000 [] \000\r\n\t [] "
     "\000[1]\000\"1\"\000 \"1\"\000\"1\" \000 \"1\" \000\r\n\t \"1\""
     "\0001,\000 1,\0001, \000 1, \000\r\n\t 1,\0001g\0001e ",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "[]\000[1,2,3]\000[\n\t1,\n\t2,\n\t3\n]\0002\0003\0001.1\0001.2"
     "\0001.3\000test_ov_json_parser_encode\000-12.3\000\"test\"\000/1"
     "/1.2\000/1/1.2/1\000A\000",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "{\"key\":1}\000 []\000[] \000 [] \000\r\n\t [] \000[1]\000\"1\""
     "\000 \"1\"\000\"1\" \000 \"1\" \000\r\n\t \"1\"\0001,\000 1,\000"
     "1, \000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}\0001",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " []\000[] \000 [] \000\r\n\t [] \000[1]\000\"1\"\000 \"1\"\000\""
     "1\" \000 \"1\" \000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000"
     "\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "[] \000 [] \000\r\n\t [] \000[1]\000\"1\"\000 \"1\"\000\"1\" "
     "\000 \"1\" \000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000\r\n"
     "\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " [] \000\r\n\t [] \000[1]\000\"1\"\000 \"1\"\000\"1\" \000 \"1\""
     " \000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000\r\n\t 1,\0001g"
     "\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 nul",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "\r\n\t [] \000[1]\000\"1\"\000 \"1\"\000\"1\" \000 \"1\" \000\r"
     "\n\t \"1\"\0001,\000 1,\0001, \000 1, \000\r\n\t 1,\0001g\0001e "
     "\0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 null\000tru",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "[1]\000\"1\"\000 \"1\"\000\"1\" \000 \"1\" \000\r\n\t \"1\"\0001"
     ",\000 1,\0001, \000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}"
     "\0001 ,\0001\r\n\t ,\r\n\t \000 null\000true \000 fals",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "\"1\"",
     true, "\"1\"", NULL},
    {"ov_json_parser:parser_decode", 100,
     "\"1\"\000 \"1\"\000\"1\" \000 \"1\" \000\r\n\t \"1\"\0001,\000 1"
     ",\0001, \000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,"
     "\0001\r\n\t ,\r\n\t \000 null\000true \000 false \000\r",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " \"1\"\000\"1\" \000 \"1\" \000\r\n\t \"1\"\0001,\000 1,\0001, "
     "\000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t"
     " ,\r\n\t \000 null\000true \000 false \000\r\n\t t",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "\"1\" \000 \"1\" \000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, "
     "\000\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t"
     " \000 null\000true \000 false \000\r\n\t true\000-",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " \"1\" \000\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000\r\n\t 1,"
     "\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 null"
     "\000true \000 false \000\r\n\t true\000-1,\000-1",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "\r\n\t \"1\"\0001,\000 1,\0001, \000 1, \000\r\n\t 1,\0001g\0001"
     "e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 null\000true \000 "
     "false \000\r\n\t true\000-1,\000-1.1e-12",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 2,
     "1,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1,\000 1,\0001, \000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}"
     "\0001 ,\0001\r\n\t ,\r\n\t \000 null\000true \000 false \000\r\n"
     "\t true\000-1,\000-1.1e-12,\0001.2E10",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " 1,\0001, \000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,"
     "\0001\r\n\t ,\r\n\t \000 null\000true \000 false \000\r\n\t true"
     "\000-1,\000-1.1e-12,\0001.2E10,\000{",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1, \000 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r"
     "\n\t ,\r\n\t \000 null\000true \000 false \000\r\n\t true\000-1,"
     "\000-1.1e-12,\0001.2E10,\000{\"key",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " 1, \000\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r"
     "\n\t \000 null\000true \000 false \000\r\n\t true\000-1,\000-1.1"
     "e-12,\0001.2E10,\000{\"key\":[ ",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "\r\n\t 1,\0001g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t "
     "\000 null\000true \000 false \000\r\n\t true\000-1,\000-1.1e-12,"
     "\0001.2E10,\000{\"key\":[ null,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1e\0001e+\000[-]\000[1.]\000[1e]\000[01]\000[-.5]\000[.5]\000[0x"
     "10]\000[-inf]\000[inf]\000[nan]\000[-nan]\000[+1]\000[1 2]\000[1"
     ".e2]\0001x\000[1e400]\000[",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1x\000[1e400]\000[-1e400]\000[1e-400]\000check_decode_empty_stri"
     "ngs\000\000[\"\",\"a\",\"\"]\000{\"a\":\"\"}\000{\"\":1,\"a\":\""
     "\"}\000{\"\":1,\"\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1g\0001e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 null\000tru"
     "e \000 false \000\r\n\t true\000-1,\000-1.1e-12,\0001.2E10,\000{"
     "\"key\":[ null, true,1",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1e \0001]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 null\000true \000"
     " false \000\r\n\t true\000-1,\000-1.1e-12,\0001.2E10,\000{\"key"
     "\":[ null, true,1, 1",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1]\0001}\0001 ,\0001\r\n\t ,\r\n\t \000 null\000true \000 false "
     "\000\r\n\t true\000-1,\000-1.1e-12,\0001.2E10,\000{\"key\":[ nul"
     "l, true,1, 1212 ",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1}\0001 ,\0001\r\n\t ,\r\n\t \000 null\000true \000 false \000\r"
     "\n\t true\000-1,\000-1.1e-12,\0001.2E10,\000{\"key\":[ null, tru"
     "e,1, 1212 \n\r,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1 ,\0001\r\n\t ,\r\n\t \000 null\000true \000 false \000\r\n\t t"
     "rue\000-1,\000-1.1e-12,\0001.2E10,\000{\"key\":[ null, true,1, 1"
     "212 \n\r, 2]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "1\r\n\t ,\r\n\t \000 null\000true \000 false \000\r\n\t true\000"
     "-1,\000-1.1e-12,\0001.2E10,\000{\"key\":[ null, true,1, 1212 \n"
     "\r, 2]}\000/k",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "true\000false\000\"abc\"\000[]\000[1,2,3]\000[\n\t1,\n\t2,\n\t3"
     "\n]\0002\0003\0001.1\0001.2\0001.3\000test_ov_json_parser_encode"
     "\000-12.3\000\"test\"\000/",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "false\000\"abc\"\000[]\000[1,2,3]\000[\n\t1,\n\t2,\n\t3\n]\0002"
     "\0003\0001.1\0001.2\0001.3\000test_ov_json_parser_encode\000-12."
     "3\000\"test\"\000/1/1.2",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " null\000true \000 false \000\r\n\t true\000-1,\000-1.1e-12,\000"
     "1.2E10,\000{\"key\":[ null, true,1, 1212 \n\r, 2]}\000/key/0\000"
     "/key/1",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "true \000 false \000\r\n\t true\000-1,\000-1.1e-12,\0001.2E10,"
     "\000{\"key\":[ null, true,1, 1212 \n\r, 2]}\000/key/0\000/key/1"
     "\000/key/",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     " false \000\r\n\t true\000-1,\000-1.1e-12,\0001.2E10,\000{\"key"
     "\":[ null, true,1, 1212 \n\r, 2]}\000/key/0\000/key/1\000/key/2"
     "\000/key",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 100,
     "\r\n\t true\000-1,\000-1.1e-12,\0001.2E10,\000{\"key\":[ null, t"
     "rue,1, 1212 \n\r, 2]}\000/key/0\000/key/1\000/key/2\000/key/3"
     "\000/key/",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "-1,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 9,
     "-1.1e-12,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "1.2E10,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 35,
     "{\"key\":[ null, true,1, 1212 \n\r, 2]}",
     true, "{\"key\":[null,true,1,1212,2]}", NULL},
    {"ov_json_parser:parser_decode", 13,
     "{\"key\":\"abc\"}",
     true, "{\"key\":\"abc\"}", NULL},
    {"ov_json_parser:parser_decode", 18,
     "{\"key\":\"abc\\\\def\"}",
     true, "{\"key\":\"abc\\\\def\"}", NULL},
    {"ov_json_parser:parser_decode", 33,
     "{\"a\":\"}\",\"b\":[\"]\",\"{\"],\"c\":\"x\\\\\"}",
     true, "{\"a\":\"}\",\"b\":[\"]\",\"{\"],\"c\":\"x\\\\\"}", NULL},
    {"ov_json_parser:parser_decode", 4,
     "[\"]\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "-1.5e+2",
     true, "-150", NULL},
    {"ov_json_parser:parser_decode", 4,
     "123 ",
     true, "123", NULL},
    {"ov_json_parser:parser_decode", 19,
     "{\"a\":1,\"b\":2,\"c\":[}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 19,
     "{\"a\":1,\"b\":2,\"c\":\"}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 18,
     "{\"a\":1,\"b\":2,\"c\":1",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 19,
     "{\"a\":1,\"b\":2,\"c\":3}",
     true, "{\"a\":1,\"b\":2,\"c\":3}", NULL},
    {"ov_json_parser:parser_decode", 8,
     "{\"a\":1,}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 9,
     "{\"a\":1, }",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 14,
     "{\"a\":1,,\"b\":1}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "[1, ]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "[-]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 4,
     "[.5]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "[inf]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "[nan]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "[1 2]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 6,
     "[1.e2]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 2,
     "1x",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "[1e400]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 8,
     "[-1e400]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 8,
     "[1e-400]",
     true, "[0]", NULL},
    {"ov_json_parser:parser_decode", 300,
     "1.11111111111111111111111111111111111111111111111111111111111111"
     "1111111111111111111111111111111111111111111111111111111111111111"
     "1111111111111111111111111111111111111111111111111111111111111111"
     "1111111111111111111111111111111111111111111111111111111111111111"
     "11111111111111111111111111111111111111111111",
     true, "1.1111111111111112", NULL},
    {"ov_json_parser:parser_decode", 4,
     "[\"\"]",
     true, "[\"\"]", NULL},
    {"ov_json_parser:parser_decode", 11,
     "[\"\",\"a\",\"\"]",
     true, "[\"\",\"a\",\"\"]", NULL},
    {"ov_json_parser:parser_decode", 8,
     "{\"a\":\"\"}",
     true, "{\"a\":\"\"}", NULL},
    {"ov_json_parser:parser_decode", 13,
     "{\"\":1,\"a\":\"\"}",
     true, "{\"\":1,\"a\":\"\"}", NULL},
    {"ov_json_parser:parser_decode", 11,
     "{\"\":1,\"\":2}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 21,
     "{\n\t\"a\":\"\",\n\t\"b\":\"x\"\n}",
     true, "{\"a\":\"\",\"b\":\"x\"}", NULL},
    {"ov_json_parser:parser_decode", 256,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk\":"
     "1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk\":"
        "1}", NULL},
    {"ov_json_parser:parser_decode", 257,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk\""
     ":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk\""
        ":1}", NULL},
    {"ov_json_parser:parser_decode", 258,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "\":1}", NULL},
    {"ov_json_parser:parser_decode", 259,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "\":1}", NULL},
    {"ov_json_parser:parser_decode", 260,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "k\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "k\":1}", NULL},
    {"ov_json_parser:parser_decode", 261,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kk\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kk\":1}", NULL},
    {"ov_json_parser:parser_decode", 262,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkk\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkk\":1}", NULL},
    {"ov_json_parser:parser_decode", 263,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkk\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkk\":1}", NULL},
    {"ov_json_parser:parser_decode", 264,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkk\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkk\":1}", NULL},
    {"ov_json_parser:parser_decode", 265,
     "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
     "kkkkkk\":1}",
     true, "{\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk"
        "kkkkkk\":1}", NULL},
    {"ov_json_parser:parser_decode", 15,
     "[1.5,-0.25e1,3]",
     true, "[1.5,-2.5,3]", NULL},
    {"ov_json_parser:parser_decode", 2,
     "42",
     true, "42", NULL},
    {"ov_json_parser:parser_decode", 3,
     "-42",
     true, "-42", NULL},
    {"ov_json_parser:parser_decode", 3,
     "0.1",
     true, "0.1", NULL},
    {"ov_json_parser:parser_decode", 5,
     "-0.25",
     true, "-0.25", NULL},
    {"ov_json_parser:parser_decode", 16,
     "9007199254740992",
     true, "9007199254740992", NULL},
    {"ov_json_parser:parser_decode", 5,
     "1e+30",
     true, "1e+30", NULL},
    {"ov_json_parser:parser_decode", 6,
     "-1e+19",
     true, "-1e+19", NULL},
    {"ov_json_parser:parser_decode", 19,
     "0.30000000000000004",
     true, "0.30000000000000004", NULL},
    {"ov_json_parser:parser_decode", 5,
     "1e-07",
     true, "1e-07", NULL},
    {"ov_json_parser:parser_decode", 23,
     "1.7976931348623157e+308",
     true, "1.7976931348623157e+308", NULL},
    {"ov_json_parser:parser_decode", 24,
     "-2.2250738585072014e-308",
     true, "-2.2250738585072014e-308", NULL},
    {"ov_json_parser:match", 43,
     "{\"\":\"\",\"a\\\"b\":\"x\\ny\",\"c\\\\d\":\"\\\"\",\"tab\\t\":1"
     "}",
     true, "{\"\":\"\",\"a\\\"b\":\"x\\ny\",\"c\\\\d\":\"\\\"\",\"tab\\t\":1"
        "}", NULL},
    {"ov_json_parser:match", 52,
     "{\n\t\"\":\"\",\n\t\"a\\\"b\":\"x\\ny\",\n\t\"c\\\\d\":\"\\\"\","
     "\n\t\"tab\\t\":1\n}",
     true, "{\"\":\"\",\"a\\\"b\":\"x\\ny\",\"c\\\\d\":\"\\\"\",\"tab\\t\":1"
        "}", NULL},
    {"ov_json_parser:parser_decode", 18,
     "{\n\t\"a\\\"b\":\"x\\ny\"\n}",
     true, "{\"a\\\"b\":\"x\\ny\"}", NULL},
    {"ov_json_parser:parser_decode", 18,
     "{\"a\":1,\"\\u0061\":2}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 15,
     "{\"a\\\"b\":\"x\\ny\"}",
     true, "{\"a\\\"b\":\"x\\ny\"}", NULL},
    {"ov_json_parser:parser_decode", 8,
     "\"\\u12G4\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "\"\037\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "\"\001\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 12,
     "{\"\\uZZZZ\":1}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 8,
     "{\"a\037\":1}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 8,
     "\"\\ud834\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 6,
     "[\"\\q\"]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "{}\n",
     true, "{}", NULL},
    {"ov_json_parser:parser_decode", 8,
     " {} \r\n\t ",
     true, "{}", NULL},
    {"ov_json_parser:parser_decode", 6,
     "[1,2]\n",
     true, "[1,2]", NULL},
    {"ov_json_parser:parser_decode", 4,
     "\"a\" ",
     true, "\"a\"", NULL},
    {"ov_json_parser:parser_decode", 5,
     "true\n",
     true, "true", NULL},
    {"ov_json_parser:parser_decode", 6,
     "null\n\n",
     true, "null", NULL},
    {"ov_json_parser:parser_decode", 5,
     "{}xyz",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "[1] 2",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 4,
     "{} ,",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 4,
     "\"a\"b",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "12x",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 6,
     "null\n0",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 1,
     "\n",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 3,
     "{}\000",
     false, NULL, "ov_json accepts trailing NUL bytes, RFC 8259 does not"},
    {"ov_json_parser:parser_decode", 5,
     "{}\n\000\000",
     false, NULL, "ov_json accepts trailing NUL bytes, RFC 8259 does not"},
    {"ov_json_parser:parser_decode", 4,
     "{}\000x",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "{\"a\":x}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 6,
     "{\"b\":2",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 8,
     "{\"b\":2,}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "{\"b\" 2}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "[1,2]",
     true, "[1,2]", NULL},
    {"ov_json_parser:parser_decode", 19,
     "{\"b\":[1,{\"c\":\"d\"}]}",
     true, "{\"b\":[1,{\"c\":\"d\"}]}", NULL},
    {"ov_json_parser:parser_decode", 5,
     "[1,x]",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "[1,2,3]",
     true, "[1,2,3]", NULL},
    {"ov_json_parser:parser_decode", 4,
     "nulx",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 6,
     "\"a\\qb\"",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 5,
     "\"new\"",
     true, "\"new\"", NULL},
    {"ov_json_parser:parser_decode", 6,
     "{\"y\":}",
     false, NULL, NULL},
    {"ov_json_parser:parser_decode", 7,
     "{\"y\":1}",
     true, "{\"y\":1}", NULL},
    {"ov_json_parser:parser_decode", 19,
     "[1,2,3,4,5,6,7,8,9]",
     true, "[1,2,3,4,5,6,7,8,9]", NULL},
    {"ov_json_parser:parser_decode", 22,
     "[1,2,3,4,5,6,7,8,9,10]",
     true, "[1,2,3,4,5,6,7,8,9,10]", NULL},
    {"ov_json_parser:parser_decode", 69,
     "{\"a\":{\"k1\":1,\"k2\":2,\"k3\":3,\"k4\":4},\"b\":{\"k5\":5,\"k"
     "6\":6,\"k7\":7,\"k8\":8}}",
     true, "{\"a\":{\"k1\":1,\"k2\":2,\"k3\":3,\"k4\":4},\"b\":{\"k5\":5,\"k"
        "6\":6,\"k7\":7,\"k8\":8}}", NULL},
    {"ov_json_parser:parser_decode", 24891,
     "{\"k0000\":0,\"k0001\":1,\"k0002\":2,\"k0003\":3,\"k0004\":4,\"k"
     "0005\":5,\"k0006\":6,\"k0007\":7,\"k0008\":8,\"k0009\":9,\"k0010"
     "\":10,\"k0011\":11,\"k0012\":12,\"k0013\":13,\"k0014\":14,\"k001"
     "5\":15,\"k0016\":16,\"k0017\":17,\"k0018\":18,\"k0019\":19,\"k00"
     "20\":20,\"k0021\":21,\"k0022\":22,\"k0023\":23,\"k0024\":24,\"k0"
     "025\":25,\"k0026\":26,\"k0027\":27,\"k0028\":28,\"k0029\":29,\"k"
     "0030\":30,\"k0031\":31,\"k0032\":32,\"k0033\":33,\"k0034\":34,\""
     "k0035\":35,\"k0036\":36,\"k0037\":37,\"k0038\":38,\"k0039\":39,"
     "\"k0040\":40,\"k0041\":41,\"k0042\":42,\"k0043\":43,\"k0044\":44"
     ",\"k0045\":45,\"k0046\":46,\"k0047\":47,\"k0048\":48,\"k0049\":4"
     "9,\"k0050\":50,\"k0051\":51,\"k0052\":52,\"k0053\":53,\"k0054\":"
     "54,\"k0055\":55,\"k0056\":56,\"k0057\":57,\"k0058\":58,\"k0059\""
     ":59,\"k0060\":60,\"k0061\":61,\"k0062\":62,\"k0063\":63,\"k0064"
     "\":64,\"k0065\":65,\"k0066\":66,\"k0067\":67,\"k0068\":68,\"k006"
     "9\":69,\"k0070\":70,\"k0071\":71,\"k0072\":72,\"k0073\":73,\"k00"
     "74\":74,\"k0075\":75,\"k0076\":76,\"k0077\":77,\"k0078\":78,\"k0"
     "079\":79,\"k0080\":80,\"k0081\":81,\"k0082\":82,\"k0083\":83,\"k"
     "0084\":84,\"k0085\":85,\"k0086\":86,\"k0087\":87,\"k0088\":88,\""
     "k0089\":89,\"k0090\":90,\"k0091\":91,\"k0092\":92,\"k0093\":93,"
     "\"k0094\":94,\"k0095\":95,\"k0096\":96,\"k0097\":97,\"k0098\":98"
     ",\"k0099\":99,\"k0100\":100,\"k0101\":101,\"k0102\":102,\"k0103"
     "\":103,\"k0104\":104,\"k0105\":105,\"k0106\":106,\"k0107\":107,"
     "\"k0108\":108,\"k0109\":109,\"k0110\":110,\"k0111\":111,\"k0112"
     "\":112,\"k0113\":113,\"k0114\":114,\"k0115\":115,\"k0116\":116,"
     "\"k0117\":117,\"k0118\":118,\"k0119\":119,\"k0120\":120,\"k0121"
     "\":121,\"k0122\":122,\"k0123\":123,\"k0124\":124,\"k0125\":125,"
     "\"k0126\":126,\"k0127\":127,\"k0128\":128,\"k0129\":129,\"k0130"
     "\":130,\"k0131\":131,\"k0132\":132,\"k0133\":133,\"k0134\":134,"
     "\"k0135\":135,\"k0136\":136,\"k0137\":137,\"k0138\":138,\"k0139"
     "\":139,\"k0140\":140,\"k0141\":141,\"k0142\":142,\"k0143\":143,"
     "\"k0144\":144,\"k0145\":145,\"k0146\":146,\"k0147\":147,\"k0148"
     "\":148,\"k0149\":149,\"k0150\":150,\"k0151\":151,\"k0152\":152,"
     "\"k0153\":153,\"k0154\":154,\"k0155\":155,\"k0156\":156,\"k0157"
     "\":157,\"k0158\":158,\"k0159\":159,\"k0160\":160,\"k0161\":161,"
     "\"k0162\":162,\"k0163\":163,\"k0164\":164,\"k0165\":165,\"k0166"
     "\":166,\"k0167\":167,\"k0168\":168,\"k0169\":169,\"k0170\":170,"
     "\"k0171\":171,\"k0172\":172,\"k0173\":173,\"k0174\":174,\"k0175"
     "\":175,\"k0176\":176,\"k0177\":177,\"k0178\":178,\"k0179\":179,"
     "\"k0180\":180,\"k0181\":181,\"k0182\":182,\"k0183\":183,\"k0184"
     "\":184,\"k0185\":185,\"k0186\":186,\"k0187\":187,\"k0188\":188,"
     "\"k0189\":189,\"k0190\":190,\"k0191\":191,\"k0192\":192,\"k0193"
     "\":193,\"k0194\":194,\"k0195\":195,\"k0196\":196,\"k0197\":197,"
     "\"k0198\":198,\"k0199\":199,\"k0200\":200,\"k0201\":201,\"k0202"
     "\":202,\"k0203\":203,\"k0204\":204,\"k0205\":205,\"k0206\":206,"
     "\"k0207\":207,\"k0208\":208,\"k0209\":209,\"k0210\":210,\"k0211"
     "\":211,\"k0212\":212,\"k0213\":213,\"k0214\":214,\"k0215\":215,"
     "\"k0216\":216,\"k0217\":217,\"k0218\":218,\"k0219\":219,\"k0220"
     "\":220,\"k0221\":221,\"k0222\":222,\"k0223\":223,\"k0224\":224,"
     "\"k0225\":225,\"k0226\":226,\"k0227\":227,\"k0228\":228,\"k0229"
     "\":229,\"k0230\":230,\"k0231\":231,\"k0232\":232,\"k0233\":233,"
     "\"k0234\":234,\"k0235\":235,\"k0236\":236,\"k0237\":237,\"k0238"
     "\":238,\"k0239\":239,\"k0240\":240,\"k0241\":241,\"k0242\":242,"
     "\"k0243\":243,\"k0244\":244,\"k0245\":245,\"k0246\":246,\"k0247"
     "\":247,\"k0248\":248,\"k0249\":249,\"k0250\":250,\"k0251\":251,"
     "\"k0252\":252,\"k0253\":253,\"k0254\":254,\"k0255\":255,\"k0256"
     "\":256,\"k0257\":257,\"k0258\":258,\"k0259\":259,\"k0260\":260,"
     "\"k0261\":261,\"k0262\":262,\"k0263\":263,\"k0264\":264,\"k0265"
     "\":265,\"k0266\":266,\"k0267\":267,\"k0268\":268,\"k0269\":269,"
     "\"k0270\":270,\"k0271\":271,\"k0272\":272,\"k0273\":273,\"k0274"
     "\":274,\"k0275\":275,\"k0276\":276,\"k0277\":277,\"k0278\":278,"
     "\"k0279\":279,\"k0280\":280,\"k0281\":281,\"k0282\":282,\"k0283"
     "\":283,\"k0284\":284,\"k0285\":285,\"k0286\":286,\"k0287\":287,"
     "\"k0288\":288,\"k0289\":289,\"k0290\":290,\"k0291\":291,\"k0292"
     "\":292,\"k0293\":293,\"k0294\":294,\"k0295\":295,\"k0296\":296,"
     "\"k0297\":297,\"k0298\":298,\"k0299\":299,\"k0300\":300,\"k0301"
     "\":301,\"k0302\":302,\"k0303\":303,\"k0304\":304,\"k0305\":305,"
     "\"k0306\":306,\"k0307\":307,\"k0308\":308,\"k0309\":309,\"k0310"
     "\":310,\"k0311\":311,\"k0312\":312,\"k0313\":313,\"k0314\":314,"
     "\"k0315\":315,\"k0316\":316,\"k0317\":317,\"k0318\":318,\"k0319"
     "\":319,\"k0320\":320,\"k0321\":321,\"k0322\":322,\"k0323\":323,"
     "\"k0324\":324,\"k0325\":325,\"k0326\":326,\"k0327\":327,\"k0328"
     "\":328,\"k0329\":329,\"k0330\":330,\"k0331\":331,\"k0332\":332,"
     "\"k0333\":333,\"k0334\":334,\"k0335\":335,\"k0336\":336,\"k0337"
     "\":337,\"k0338\":338,\"k0339\":339,\"k0340\":340,\"k0341\":341,"
     "\"k0342\":342,\"k0343\":343,\"k0344\":344,\"k0345\":345,\"k0346"
     "\":346,\"k0347\":347,\"k0348\":348,\"k0349\":349,\"k0350\":350,"
     "\"k0351\":351,\"k0352\":352,\"k0353\":353,\"k0354\":354,\"k0355"
     "\":355,\"k0356\":356,\"k0357\":357,\"k0358\":358,\"k0359\":359,"
     "\"k0360\":360,\"k0361\":361,\"k0362\":362,\"k0363\":363,\"k0364"
     "\":364,\"k0365\":365,\"k0366\":366,\"k0367\":367,\"k0368\":368,"
     "\"k0369\":369,\"k0370\":370,\"k0371\":371,\"k0372\":372,\"k0373"
     "\":373,\"k0374\":374,\"k0375\":375,\"k0376\":376,\"k0377\":377,"
     "\"k0378\":378,\"k0379\":379,\"k0380\":380,\"k0381\":381,\"k0382"
     "\":382,\"k0383\":383,\"k0384\":384,\"k0385\":385,\"k0386\":386,"
     "\"k0387\":387,\"k0388\":388,\"k0389\":389,\"k0390\":390,\"k0391"
     "\":391,\"k0392\":392,\"k0393\":393,\"k0394\":394,\"k0395\":395,"
     "\"k0396\":396,\"k0397\":397,\"k0398\":398,\"k0399\":399,\"k0400"
     "\":400,\"k0401\":401,\"k0402\":402,\"k0403\":403,\"k0404\":404,"
     "\"k0405\":405,\"k0406\":406,\"k0407\":407,\"k0408\":408,\"k0409"
     "\":409,\"k0410\":410,\"k0411\":411,\"k0412\":412,\"k0413\":413,"
     "\"k0414\":414,\"k0415\":415,\"k0416\":416,\"k0417\":417,\"k0418"
     "\":418,\"k0419\":419,\"k0420\":420,\"k0421\":421,\"k0422\":422,"
     "\"k0423\":423,\"k0424\":424,\"k0425\":425,\"k0426\":426,\"k0427"
     "\":427,\"k0428\":428,\"k0429\":429,\"k0430\":430,\"k0431\":431,"
     "\"k0432\":432,\"k0433\":433,\"k0434\":434,\"k0435\":435,\"k0436"
     "\":436,\"k0437\":437,\"k0438\":438,\"k0439\":439,\"k0440\":440,"
     "\"k0441\":441,\"k0442\":442,\"k0443\":443,\"k0444\":444,\"k0445"
     "\":445,\"k0446\":446,\"k0447\":447,\"k0448\":448,\"k0449\":449,"
     "\"k0450\":450,\"k0451\":451,\"k0452\":452,\"k0453\":453,\"k0454"
     "\":454,\"k0455\":455,\"k0456\":456,\"k0457\":457,\"k0458\":458,"
     "\"k0459\":459,\"k0460\":460,\"k0461\":461,\"k0462\":462,\"k0463"
     "\":463,\"k0464\":464,\"k0465\":465,\"k0466\":466,\"k0467\":467,"
     "\"k0468\":468,\"k0469\":469,\"k0470\":470,\"k0471\":471,\"k0472"
     "\":472,\"k0473\":473,\"k0474\":474,\"k0475\":475,\"k0476\":476,"
     "\"k0477\":477,\"k0478\":478,\"k0479\":479,\"k0480\":480,\"k0481"
     "\":481,\"k0482\":482,\"k0483\":483,\"k0484\":484,\"k0485\":485,"
     "\"k0486\":486,\"k0487\":487,\"k0488\":488,\"k0489\":489,\"k0490"
     "\":490,\"k0491\":491,\"k0492\":492,\"k0493\":493,\"k0494\":494,"
     "\"k0495\":495,\"k0496\":496,\"k0497\":497,\"k0498\":498,\"k0499"
     "\":499,\"k0500\":500,\"k0501\":501,\"k0502\":502,\"k0503\":503,"
     "\"k0504\":504,\"k0505\":505,\"k0506\":506,\"k0507\":507,\"k0508"
     "\":508,\"k0509\":509,\"k0510\":510,\"k0511\":511,\"k0512\":512,"
     "\"k0513\":513,\"k0514\":514,\"k0515\":515,\"k0516\":516,\"k0517"
     "\":517,\"k0518\":518,\"k0519\":519,\"k0520\":520,\"k0521\":521,"
     "\"k0522\":522,\"k0523\":523,\"k0524\":524,\"k0525\":525,\"k0526"
     "\":526,\"k0527\":527,\"k0528\":528,\"k0529\":529,\"k0530\":530,"
     "\"k0531\":531,\"k0532\":532,\"k0533\":533,\"k0534\":534,\"k0535"
     "\":535,\"k0536\":536,\"k0537\":537,\"k0538\":538,\"k0539\":539,"
     "\"k0540\":540,\"k0541\":541,\"k0542\":542,\"k0543\":543,\"k0544"
     "\":544,\"k0545\":545,\"k0546\":546,\"k0547\":547,\"k0548\":548,"
     "\"k0549\":549,\"k0550\":550,\"k0551\":551,\"k0552\":552,\"k0553"
     "\":553,\"k0554\":554,\"k0555\":555,\"k0556\":556,\"k0557\":557,"
     "\"k0558\":558,\"k0559\":559,\"k0560\":560,\"k0561\":561,\"k0562"
     "\":562,\"k0563\":563,\"k0564\":564,\"k0565\":565,\"k0566\":566,"
     "\"k0567\":567,\"k0568\":568,\"k0569\":569,\"k0570\":570,\"k0571"
     "\":571,\"k0572\":572,\"k0573\":573,\"k0574\":574,\"k0575\":575,"
     "\"k0576\":576,\"k0577\":577,\"k0578\":578,\"k0579\":579,\"k0580"
     "\":580,\"k0581\":581,\"k0582\":582,\"k0583\":583,\"k0584\":584,"
     "\"k0585\":585,\"k0586\":586,\"k0587\":587,\"k0588\":588,\"k0589"
     "\":589,\"k0590\":590,\"k0591\":591,\"k0592\":592,\"k0593\":593,"
     "\"k0594\":594,\"k0595\":595,\"k0596\":596,\"k0597\":597,\"k0598"
     "\":598,\"k0599\":599,\"k0600\":600,\"k0601\":601,\"k0602\":602,"
     "\"k0603\":603,\"k0604\":604,\"k0605\":605,\"k0606\":606,\"k0607"
     "\":607,\"k0608\":608,\"k0609\":609,\"k0610\":610,\"k0611\":611,"
     "\"k0612\":612,\"k0613\":613,\"k0614\":614,\"k0615\":615,\"k0616"
     "\":616,\"k0617\":617,\"k0618\":618,\"k0619\":619,\"k0620\":620,"
     "\"k0621\":621,\"k0622\":622,\"k0623\":623,\"k0624\":624,\"k0625"
     "\":625,\"k0626\":626,\"k0627\":627,\"k0628\":628,\"k0629\":629,"
     "\"k0630\":630,\"k0631\":631,\"k0632\":632,\"k0633\":633,\"k0634"
     "\":634,\"k0635\":635,\"k0636\":636,\"k0637\":637,\"k0638\":638,"
     "\"k0639\":639,\"k0640\":640,\"k0641\":641,\"k0642\":642,\"k0643"
     "\":643,\"k0644\":644,\"k0645\":645,\"k0646\":646,\"k0647\":647,"
     "\"k0648\":648,\"k0649\":649,\"k0650\":650,\"k0651\":651,\"k0652"
     "\":652,\"k0653\":653,\"k0654\":654,\"k0655\":655,\"k0656\":656,"
     "\"k0657\":657,\"k0658\":658,\"k0659\":659,\"k0660\":660,\"k0661"
     "\":661,\"k0662\":662,\"k0663\":663,\"k0664\":664,\"k0665\":665,"
     "\"k0666\":666,\"k0667\":667,\"k0668\":668,\"k0669\":669,\"k0670"
     "\":670,\"k0671\":671,\"k0672\":672,\"k0673\":673,\"k0674\":674,"
     "\"k0675\":675,\"k0676\":676,\"k0677\":677,\"k0678\":678,\"k0679"
     "\":679,\"k0680\":680,\"k0681\":681,\"k0682\":682,\"k0683\":683,"
     "\"k0684\":684,\"k0685\":685,\"k0686\":686,\"k0687\":687,\"k0688"
     "\":688,\"k0689\":689,\"k0690\":690,\"k0691\":691,\"k0692\":692,"
     "\"k0693\":693,\"k0694\":694,\"k0695\":695,\"k0696\":696,\"k0697"
     "\":697,\"k0698\":698,\"k0699\":699,\"k0700\":700,\"k0701\":701,"
     "\"k0702\":702,\"k0703\":703,\"k0704\":704,\"k0705\":705,\"k0706"
     "\":706,\"k0707\":707,\"k0708\":708,\"k0709\":709,\"k0710\":710,"
     "\"k0711\":711,\"k0712\":712,\"k0713\":713,\"k0714\":714,\"k0715"
     "\":715,\"k0716\":716,\"k0717\":717,\"k0718\":718,\"k0719\":719,"
     "\"k0720\":720,\"k0721\":721,\"k0722\":722,\"k0723\":723,\"k0724"
     "\":724,\"k0725\":725,\"k0726\":726,\"k0727\":727,\"k0728\":728,"
     "\"k0729\":729,\"k0730\":730,\"k0731\":731,\"k0732\":732,\"k0733"
     "\":733,\"k0734\":734,\"k0735\":735,\"k0736\":736,\"k0737\":737,"
     "\"k0738\":738,\"k0739\":739,\"k0740\":740,\"k0741\":741,\"k0742"
     "\":742,\"k0743\":743,\"k0744\":744,\"k0745\":745,\"k0746\":746,"
     "\"k0747\":747,\"k0748\":748,\"k0749\":749,\"k0750\":750,\"k0751"
     "\":751,\"k0752\":752,\"k0753\":753,\"k0754\":754,\"k0755\":755,"
     "\"k0756\":756,\"k0757\":757,\"k0758\":758,\"k0759\":759,\"k0760"
     "\":760,\"k0761\":761,\"k0762\":762,\"k0763\":763,\"k0764\":764,"
     "\"k0765\":765,\"k0766\":766,\"k0767\":767,\"k0768\":768,\"k0769"
     "\":769,\"k0770\":770,\"k0771\":771,\"k0772\":772,\"k0773\":773,"
     "\"k0774\":774,\"k0775\":775,\"k0776\":776,\"k0777\":777,\"k0778"
     "\":778,\"k0779\":779,\"k0780\":780,\"k0781\":781,\"k0782\":782,"
     "\"k0783\":783,\"k0784\":784,\"k0785\":785,\"k0786\":786,\"k0787"
     "\":787,\"k0788\":788,\"k0789\":789,\"k0790\":790,\"k0791\":791,"
     "\"k0792\":792,\"k0793\":793,\"k0794\":794,\"k0795\":795,\"k0796"
     "\":796,\"k0797\":797,\"k0798\":798,\"k0799\":799,\"k0800\":800,"
     "\"k0801\":801,\"k0802\":802,\"k0803\":803,\"k0804\":804,\"k0805"
     "\":805,\"k0806\":806,\"k0807\":807,\"k0808\":808,\"k0809\":809,"
     "\"k0810\":810,\"k0811\":811,\"k0812\":812,\"k0813\":813,\"k0814"
     "\":814,\"k0815\":815,\"k0816\":816,\"k0817\":817,\"k0818\":818,"
     "\"k0819\":819,\"k0820\":820,\"k0821\":821,\"k0822\":822,\"k0823"
     "\":823,\"k0824\":824,\"k0825\":825,\"k0826\":826,\"k0827\":827,"
     "\"k0828\":828,\"k0829\":829,\"k0830\":830,\"k0831\":831,\"k0832"
     "\":832,\"k0833\":833,\"k0834\":834,\"k0835\":835,\"k0836\":836,"
     "\"k0837\":837,\"k0838\":838,\"k0839\":839,\"k0840\":840,\"k0841"
     "\":841,\"k0842\":842,\"k0843\":843,\"k0844\":844,\"k0845\":845,"
     "\"k0846\":846,\"k0847\":847,\"k0848\":848,\"k0849\":849,\"k0850"
     "\":850,\"k0851\":851,\"k0852\":852,\"k0853\":853,\"k0854\":854,"
     "\"k0855\":855,\"k0856\":856,\"k0857\":857,\"k0858\":858,\"k0859"
     "\":859,\"k0860\":860,\"k0861\":861,\"k0862\":862,\"k0863\":863,"
     "\"k0864\":864,\"k0865\":865,\"k0866\":866,\"k0867\":867,\"k0868"
     "\":868,\"k0869\":869,\"k0870\":870,\"k0871\":871,\"k0872\":872,"
     "\"k0873\":873,\"k0874\":874,\"k0875\":875,\"k0876\":876,\"k0877"
     "\":877,\"k0878\":878,\"k0879\":879,\"k0880\":880,\"k0881\":881,"
     "\"k0882\":882,\"k0883\":883,\"k0884\":884,\"k0885\":885,\"k0886"
     "\":886,\"k0887\":887,\"k0888\":888,\"k0889\":889,\"k0890\":890,"
     "\"k0891\":891,\"k0892\":892,\"k0893\":893,\"k0894\":894,\"k0895"
     "\":895,\"k0896\":896,\"k0897\":897,\"k0898\":898,\"k0899\":899,"
     "\"k0900\":900,\"k0901\":901,\"k0902\":902,\"k0903\":903,\"k0904"
     "\":904,\"k0905\":905,\"k0906\":906,\"k0907\":907,\"k0908\":908,"
     "\"k0909\":909,\"k0910\":910,\"k0911\":911,\"k0912\":912,\"k0913"
     "\":913,\"k0914\":914,\"k0915\":915,\"k0916\":916,\"k0917\":917,"
     "\"k0918\":918,\"k0919\":919,\"k0920\":920,\"k0921\":921,\"k0922"
     "\":922,\"k0923\":923,\"k0924\":924,\"k0925\":925,\"k0926\":926,"
     "\"k0927\":927,\"k0928\":928,\"k0929\":929,\"k0930\":930,\"k0931"
     "\":931,\"k0932\":932,\"k0933\":933,\"k0934\":934,\"k0935\":935,"
     "\"k0936\":936,\"k0937\":937,\"k0938\":938,\"k0939\":939,\"k0940"
     "\":940,\"k0941\":941,\"k0942\":942,\"k0943\":943,\"k0944\":944,"
     "\"k0945\":945,\"k0946\":946,\"k0947\":947,\"k0948\":948,\"k0949"
     "\":949,\"k0950\":950,\"k0951\":951,\"k0952\":952,\"k0953\":953,"
     "\"k0954\":954,\"k0955\":955,\"k0956\":956,\"k0957\":957,\"k0958"
     "\":958,\"k0959\":959,\"k0960\":960,\"k0961\":961,\"k0962\":962,"
     "\"k0963\":963,\"k0964\":964,\"k0965\":965,\"k0966\":966,\"k0967"
     "\":967,\"k0968\":968,\"k0969\":969,\"k0970\":970,\"k0971\":971,"
     "\"k0972\":972,\"k0973\":973,\"k0974\":974,\"k0975\":975,\"k0976"
     "\":976,\"k0977\":977,\"k0978\":978,\"k0979\":979,\"k0980\":980,"
     "\"k0981\":981,\"k0982\":982,\"k0983\":983,\"k0984\":984,\"k0985"
     "\":985,\"k0986\":986,\"k0987\":987,\"k0988\":988,\"k0989\":989,"
     "\"k0990\":990,\"k0991\":991,\"k0992\":992,\"k0993\":993,\"k0994"
     "\":994,\"k0995\":995,\"k0996\":996,\"k0997\":997,\"k0998\":998,"
     "\"k0999\":999,\"k1000\":1000,\"k1001\":1001,\"k1002\":1002,\"k10"
     "03\":1003,\"k1004\":1004,\"k1005\":1005,\"k1006\":1006,\"k1007\""
     ":1007,\"k1008\":1008,\"k1009\":1009,\"k1010\":1010,\"k1011\":101"
     "1,\"k1012\":1012,\"k1013\":1013,\"k1014\":1014,\"k1015\":1015,\""
     "k1016\":1016,\"k1017\":1017,\"k1018\":1018,\"k1019\":1019,\"k102"
     "0\":1020,\"k1021\":1021,\"k1022\":1022,\"k1023\":1023,\"k1024\":"
     "1024,\"k1025\":1025,\"k1026\":1026,\"k1027\":1027,\"k1028\":1028"
     ",\"k1029\":1029,\"k1030\":1030,\"k1031\":1031,\"k1032\":1032,\"k"
     "1033\":1033,\"k1034\":1034,\"k1035\":1035,\"k1036\":1036,\"k1037"
     "\":1037,\"k1038\":1038,\"k1039\":1039,\"k1040\":1040,\"k1041\":1"
     "041,\"k1042\":1042,\"k1043\":1043,\"k1044\":1044,\"k1045\":1045,"
     "\"k1046\":1046,\"k1047\":1047,\"k1048\":1048,\"k1049\":1049,\"k1"
     "050\":1050,\"k1051\":1051,\"k1052\":1052,\"k1053\":1053,\"k1054"
     "\":1054,\"k1055\":1055,\"k1056\":1056,\"k1057\":1057,\"k1058\":1"
     "058,\"k1059\":1059,\"k1060\":1060,\"k1061\":1061,\"k1062\":1062,"
     "\"k1063\":1063,\"k1064\":1064,\"k1065\":1065,\"k1066\":1066,\"k1"
     "067\":1067,\"k1068\":1068,\"k1069\":1069,\"k1070\":1070,\"k1071"
     "\":1071,\"k1072\":1072,\"k1073\":1073,\"k1074\":1074,\"k1075\":1"
     "075,\"k1076\":1076,\"k1077\":1077,\"k1078\":1078,\"k1079\":1079,"
     "\"k1080\":1080,\"k1081\":1081,\"k1082\":1082,\"k1083\":1083,\"k1"
     "084\":1084,\"k1085\":1085,\"k1086\":1086,\"k1087\":1087,\"k1088"
     "\":1088,\"k1089\":1089,\"k1090\":1090,\"k1091\":1091,\"k1092\":1"
     "092,\"k1093\":1093,\"k1094\":1094,\"k1095\":1095,\"k1096\":1096,"
     "\"k1097\":1097,\"k1098\":1098,\"k1099\":1099,\"k1100\":1100,\"k1"
     "101\":1101,\"k1102\":1102,\"k1103\":1103,\"k1104\":1104,\"k1105"
     "\":1105,\"k1106\":1106,\"k1107\":1107,\"k1108\":1108,\"k1109\":1"
     "109,\"k1110\":1110,\"k1111\":1111,\"k1112\":1112,\"k1113\":1113,"
     "\"k1114\":1114,\"k1115\":1115,\"k1116\":1116,\"k1117\":1117,\"k1"
     "118\":1118,\"k1119\":1119,\"k1120\":1120,\"k1121\":1121,\"k1122"
     "\":1122,\"k1123\":1123,\"k1124\":1124,\"k1125\":1125,\"k1126\":1"
     "126,\"k1127\":1127,\"k1128\":1128,\"k1129\":1129,\"k1130\":1130,"
     "\"k1131\":1131,\"k1132\":1132,\"k1133\":1133,\"k1134\":1134,\"k1"
     "135\":1135,\"k1136\":1136,\"k1137\":1137,\"k1138\":1138,\"k1139"
     "\":1139,\"k1140\":1140,\"k1141\":1141,\"k1142\":1142,\"k1143\":1"
     "143,\"k1144\":1144,\"k1145\":1145,\"k1146\":1146,\"k1147\":1147,"
     "\"k1148\":1148,\"k1149\":1149,\"k1150\":1150,\"k1151\":1151,\"k1"
     "152\":1152,\"k1153\":1153,\"k1154\":1154,\"k1155\":1155,\"k1156"
     "\":1156,\"k1157\":1157,\"k1158\":1158,\"k1159\":1159,\"k1160\":1"
     "160,\"k1161\":1161,\"k1162\":1162,\"k1163\":1163,\"k1164\":1164,"
     "\"k1165\":1165,\"k1166\":1166,\"k1167\":1167,\"k1168\":1168,\"k1"
     "169\":1169,\"k1170\":1170,\"k1171\":1171,\"k1172\":1172,\"k1173"
     "\":1173,\"k1174\":1174,\"k1175\":1175,\"k1176\":1176,\"k1177\":1"
     "177,\"k1178\":1178,\"k1179\":1179,\"k1180\":1180,\"k1181\":1181,"
     "\"k1182\":1182,\"k1183\":1183,\"k1184\":1184,\"k1185\":1185,\"k1"
     "186\":1186,\"k1187\":1187,\"k1188\":1188,\"k1189\":1189,\"k1190"
     "\":1190,\"k1191\":1191,\"k1192\":1192,\"k1193\":1193,\"k1194\":1"
     "194,\"k1195\":1195,\"k1196\":1196,\"k1197\":1197,\"k1198\":1198,"
     "\"k1199\":1199,\"k1200\":1200,\"k1201\":1201,\"k1202\":1202,\"k1"
     "203\":1203,\"k1204\":1204,\"k1205\":1205,\"k1206\":1206,\"k1207"
     "\":1207,\"k1208\":1208,\"k1209\":1209,\"k1210\":1210,\"k1211\":1"
     "211,\"k1212\":1212,\"k1213\":1213,\"k1214\":1214,\"k1215\":1215,"
     "\"k1216\":1216,\"k1217\":1217,\"k1218\":1218,\"k1219\":1219,\"k1"
     "220\":1220,\"k1221\":1221,\"k1222\":1222,\"k1223\":1223,\"k1224"
     "\":1224,\"k1225\":1225,\"k1226\":1226,\"k1227\":1227,\"k1228\":1"
     "228,\"k1229\":1229,\"k1230\":1230,\"k1231\":1231,\"k1232\":1232,"
     "\"k1233\":1233,\"k1234\":1234,\"k1235\":1235,\"k1236\":1236,\"k1"
     "237\":1237,\"k1238\":1238,\"k1239\":1239,\"k1240\":1240,\"k1241"
     "\":1241,\"k1242\":1242,\"k1243\":1243,\"k1244\":1244,\"k1245\":1"
     "245,\"k1246\":1246,\"k1247\":1247,\"k1248\":1248,\"k1249\":1249,"
     "\"k1250\":1250,\"k1251\":1251,\"k1252\":1252,\"k1253\":1253,\"k1"
     "254\":1254,\"k1255\":1255,\"k1256\":1256,\"k1257\":1257,\"k1258"
     "\":1258,\"k1259\":1259,\"k1260\":1260,\"k1261\":1261,\"k1262\":1"
     "262,\"k1263\":1263,\"k1264\":1264,\"k1265\":1265,\"k1266\":1266,"
     "\"k1267\":1267,\"k1268\":1268,\"k1269\":1269,\"k1270\":1270,\"k1"
     "271\":1271,\"k1272\":1272,\"k1273\":1273,\"k1274\":1274,\"k1275"
     "\":1275,\"k1276\":1276,\"k1277\":1277,\"k1278\":1278,\"k1279\":1"
     "279,\"k1280\":1280,\"k1281\":1281,\"k1282\":1282,\"k1283\":1283,"
     "\"k1284\":1284,\"k1285\":1285,\"k1286\":1286,\"k1287\":1287,\"k1"
     "288\":1288,\"k1289\":1289,\"k1290\":1290,\"k1291\":1291,\"k1292"
     "\":1292,\"k1293\":1293,\"k1294\":1294,\"k1295\":1295,\"k1296\":1"
     "296,\"k1297\":1297,\"k1298\":1298,\"k1299\":1299,\"k1300\":1300,"
     "\"k1301\":1301,\"k1302\":1302,\"k1303\":1303,\"k1304\":1304,\"k1"
     "305\":1305,\"k1306\":1306,\"k1307\":1307,\"k1308\":1308,\"k1309"
     "\":1309,\"k1310\":1310,\"k1311\":1311,\"k1312\":1312,\"k1313\":1"
     "313,\"k1314\":1314,\"k1315\":1315,\"k1316\":1316,\"k1317\":1317,"
     "\"k1318\":1318,\"k1319\":1319,\"k1320\":1320,\"k1321\":1321,\"k1"
     "322\":1322,\"k1323\":1323,\"k1324\":1324,\"k1325\":1325,\"k1326"
     "\":1326,\"k1327\":1327,\"k1328\":1328,\"k1329\":1329,\"k1330\":1"
     "330,\"k1331\":1331,\"k1332\":1332,\"k1333\":1333,\"k1334\":1334,"
     "\"k1335\":1335,\"k1336\":1336,\"k1337\":1337,\"k1338\":1338,\"k1"
     "339\":1339,\"k1340\":1340,\"k1341\":1341,\"k1342\":1342,\"k1343"
     "\":1343,\"k1344\":1344,\"k1345\":1345,\"k1346\":1346,\"k1347\":1"
     "347,\"k1348\":1348,\"k1349\":1349,\"k1350\":1350,\"k1351\":1351,"
     "\"k1352\":1352,\"k1353\":1353,\"k1354\":1354,\"k1355\":1355,\"k1"
     "356\":1356,\"k1357\":1357,\"k1358\":1358,\"k1359\":1359,\"k1360"
     "\":1360,\"k1361\":1361,\"k1362\":1362,\"k1363\":1363,\"k1364\":1"
     "364,\"k1365\":1365,\"k1366\":1366,\"k1367\":1367,\"k1368\":1368,"
     "\"k1369\":1369,\"k1370\":1370,\"k1371\":1371,\"k1372\":1372,\"k1"
     "373\":1373,\"k1374\":1374,\"k1375\":1375,\"k1376\":1376,\"k1377"
     "\":1377,\"k1378\":1378,\"k1379\":1379,\"k1380\":1380,\"k1381\":1"
     "381,\"k1382\":1382,\"k1383\":1383,\"k1384\":1384,\"k1385\":1385,"
     "\"k1386\":1386,\"k1387\":1387,\"k1388\":1388,\"k1389\":1389,\"k1"
     "390\":1390,\"k1391\":1391,\"k1392\":1392,\"k1393\":1393,\"k1394"
     "\":1394,\"k1395\":1395,\"k1396\":1396,\"k1397\":1397,\"k1398\":1"
     "398,\"k1399\":1399,\"k1400\":1400,\"k1401\":1401,\"k1402\":1402,"
     "\"k1403\":1403,\"k1404\":1404,\"k1405\":1405,\"k1406\":1406,\"k1"
     "407\":1407,\"k1408\":1408,\"k1409\":1409,\"k1410\":1410,\"k1411"
     "\":1411,\"k1412\":1412,\"k1413\":1413,\"k1414\":1414,\"k1415\":1"
     "415,\"k1416\":1416,\"k1417\":1417,\"k1418\":1418,\"k1419\":1419,"
     "\"k1420\":1420,\"k1421\":1421,\"k1422\":1422,\"k1423\":1423,\"k1"
     "424\":1424,\"k1425\":1425,\"k1426\":1426,\"k1427\":1427,\"k1428"
     "\":1428,\"k1429\":1429,\"k1430\":1430,\"k1431\":1431,\"k1432\":1"
     "432,\"k1433\":1433,\"k1434\":1434,\"k1435\":1435,\"k1436\":1436,"
     "\"k1437\":1437,\"k1438\":1438,\"k1439\":1439,\"k1440\":1440,\"k1"
     "441\":1441,\"k1442\":1442,\"k1443\":1443,\"k1444\":1444,\"k1445"
     "\":1445,\"k1446\":1446,\"k1447\":1447,\"k1448\":1448,\"k1449\":1"
     "449,\"k1450\":1450,\"k1451\":1451,\"k1452\":1452,\"k1453\":1453,"
     "\"k1454\":1454,\"k1455\":1455,\"k1456\":1456,\"k1457\":1457,\"k1"
     "458\":1458,\"k1459\":1459,\"k1460\":1460,\"k1461\":1461,\"k1462"
     "\":1462,\"k1463\":1463,\"k1464\":1464,\"k1465\":1465,\"k1466\":1"
     "466,\"k1467\":1467,\"k1468\":1468,\"k1469\":1469,\"k1470\":1470,"
     "\"k1471\":1471,\"k1472\":1472,\"k1473\":1473,\"k1474\":1474,\"k1"
     "475\":1475,\"k1476\":1476,\"k1477\":1477,\"k1478\":1478,\"k1479"
     "\":1479,\"k1480\":1480,\"k1481\":1481,\"k1482\":1482,\"k1483\":1"
     "483,\"k1484\":1484,\"k1485\":1485,\"k1486\":1486,\"k1487\":1487,"
     "\"k1488\":1488,\"k1489\":1489,\"k1490\":1490,\"k1491\":1491,\"k1"
     "492\":1492,\"k1493\":1493,\"k1494\":1494,\"k1495\":1495,\"k1496"
     "\":1496,\"k1497\":1497,\"k1498\":1498,\"k1499\":1499,\"k1500\":1"
     "500,\"k1501\":1501,\"k1502\":1502,\"k1503\":1503,\"k1504\":1504,"
     "\"k1505\":1505,\"k1506\":1506,\"k1507\":1507,\"k1508\":1508,\"k1"
     "509\":1509,\"k1510\":1510,\"k1511\":1511,\"k1512\":1512,\"k1513"
     "\":1513,\"k1514\":1514,\"k1515\":1515,\"k1516\":1516,\"k1517\":1"
     "517,\"k1518\":1518,\"k1519\":1519,\"k1520\":1520,\"k1521\":1521,"
     "\"k1522\":1522,\"k1523\":1523,\"k1524\":1524,\"k1525\":1525,\"k1"
     "526\":1526,\"k1527\":1527,\"k1528\":1528,\"k1529\":1529,\"k1530"
     "\":1530,\"k1531\":1531,\"k1532\":1532,\"k1533\":1533,\"k1534\":1"
     "534,\"k1535\":1535,\"k1536\":1536,\"k1537\":1537,\"k1538\":1538,"
     "\"k1539\":1539,\"k1540\":1540,\"k1541\":1541,\"k1542\":1542,\"k1"
     "543\":1543,\"k1544\":1544,\"k1545\":1545,\"k1546\":1546,\"k1547"
     "\":1547,\"k1548\":1548,\"k1549\":1549,\"k1550\":1550,\"k1551\":1"
     "551,\"k1552\":1552,\"k1553\":1553,\"k1554\":1554,\"k1555\":1555,"
     "\"k1556\":1556,\"k1557\":1557,\"k1558\":1558,\"k1559\":1559,\"k1"
     "560\":1560,\"k1561\":1561,\"k1562\":1562,\"k1563\":1563,\"k1564"
     "\":1564,\"k1565\":1565,\"k1566\":1566,\"k1567\":1567,\"k1568\":1"
     "568,\"k1569\":1569,\"k1570\":1570,\"k1571\":1571,\"k1572\":1572,"
     "\"k1573\":1573,\"k1574\":1574,\"k1575\":1575,\"k1576\":1576,\"k1"
     "577\":1577,\"k1578\":1578,\"k1579\":1579,\"k1580\":1580,\"k1581"
     "\":1581,\"k1582\":1582,\"k1583\":1583,\"k1584\":1584,\"k1585\":1"
     "585,\"k1586\":1586,\"k1587\":1587,\"k1588\":1588,\"k1589\":1589,"
     "\"k1590\":1590,\"k1591\":1591,\"k1592\":1592,\"k1593\":1593,\"k1"
     "594\":1594,\"k1595\":1595,\"k1596\":1596,\"k1597\":1597,\"k1598"
     "\":1598,\"k1599\":1599,\"k1600\":1600,\"k1601\":1601,\"k1602\":1"
     "602,\"k1603\":1603,\"k1604\":1604,\"k1605\":1605,\"k1606\":1606,"
     "\"k1607\":1607,\"k1608\":1608,\"k1609\":1609,\"k1610\":1610,\"k1"
     "611\":1611,\"k1612\":1612,\"k1613\":1613,\"k1614\":1614,\"k1615"
     "\":1615,\"k1616\":1616,\"k1617\":1617,\"k1618\":1618,\"k1619\":1"
     "619,\"k1620\":1620,\"k1621\":1621,\"k1622\":1622,\"k1623\":1623,"
     "\"k1624\":1624,\"k1625\":1625,\"k1626\":1626,\"k1627\":1627,\"k1"
     "628\":1628,\"k1629\":1629,\"k1630\":1630,\"k1631\":1631,\"k1632"
     "\":1632,\"k1633\":1633,\"k1634\":1634,\"k1635\":1635,\"k1636\":1"
     "636,\"k1637\":1637,\"k1638\":1638,\"k1639\":1639,\"k1640\":1640,"
     "\"k1641\":1641,\"k1642\":1642,\"k1643\":1643,\"k1644\":1644,\"k1"
     "645\":1645,\"k1646\":1646,\"k1647\":1647,\"k1648\":1648,\"k1649"
     "\":1649,\"k1650\":1650,\"k1651\":1651,\"k1652\":1652,\"k1653\":1"
     "653,\"k1654\":1654,\"k1655\":1655,\"k1656\":1656,\"k1657\":1657,"
     "\"k1658\":1658,\"k1659\":1659,\"k1660\":1660,\"k1661\":1661,\"k1"
     "662\":1662,\"k1663\":1663,\"k1664\":1664,\"k1665\":1665,\"k1666"
     "\":1666,\"k1667\":1667,\"k1668\":1668,\"k1669\":1669,\"k1670\":1"
     "670,\"k1671\":1671,\"k1672\":1672,\"k1673\":1673,\"k1674\":1674,"
     "\"k1675\":1675,\"k1676\":1676,\"k1677\":1677,\"k1678\":1678,\"k1"
     "679\":1679,\"k1680\":1680,\"k1681\":1681,\"k1682\":1682,\"k1683"
     "\":1683,\"k1684\":1684,\"k1685\":1685,\"k1686\":1686,\"k1687\":1"
     "687,\"k1688\":1688,\"k1689\":1689,\"k1690\":1690,\"k1691\":1691,"
     "\"k1692\":1692,\"k1693\":1693,\"k1694\":1694,\"k1695\":1695,\"k1"
     "696\":1696,\"k1697\":1697,\"k1698\":1698,\"k1699\":1699,\"k1700"
     "\":1700,\"k1701\":1701,\"k1702\":1702,\"k1703\":1703,\"k1704\":1"
     "704,\"k1705\":1705,\"k1706\":1706,\"k1707\":1707,\"k1708\":1708,"
     "\"k1709\":1709,\"k1710\":1710,\"k1711\":1711,\"k1712\":1712,\"k1"
     "713\":1713,\"k1714\":1714,\"k1715\":1715,\"k1716\":1716,\"k1717"
     "\":1717,\"k1718\":1718,\"k1719\":1719,\"k1720\":1720,\"k1721\":1"
     "721,\"k1722\":1722,\"k1723\":1723,\"k1724\":1724,\"k1725\":1725,"
     "\"k1726\":1726,\"k1727\":1727,\"k1728\":1728,\"k1729\":1729,\"k1"
     "730\":1730,\"k1731\":1731,\"k1732\":1732,\"k1733\":1733,\"k1734"
     "\":1734,\"k1735\":1735,\"k1736\":1736,\"k1737\":1737,\"k1738\":1"
     "738,\"k1739\":1739,\"k1740\":1740,\"k1741\":1741,\"k1742\":1742,"
     "\"k1743\":1743,\"k1744\":1744,\"k1745\":1745,\"k1746\":1746,\"k1"
     "747\":1747,\"k1748\":1748,\"k1749\":1749,\"k1750\":1750,\"k1751"
     "\":1751,\"k1752\":1752,\"k1753\":1753,\"k1754\":1754,\"k1755\":1"
     "755,\"k1756\":1756,\"k1757\":1757,\"k1758\":1758,\"k1759\":1759,"
     "\"k1760\":1760,\"k1761\":1761,\"k1762\":1762,\"k1763\":1763,\"k1"
     "764\":1764,\"k1765\":1765,\"k1766\":1766,\"k1767\":1767,\"k1768"
     "\":1768,\"k1769\":1769,\"k1770\":1770,\"k1771\":1771,\"k1772\":1"
     "772,\"k1773\":1773,\"k1774\":1774,\"k1775\":1775,\"k1776\":1776,"
     "\"k1777\":1777,\"k1778\":1778,\"k1779\":1779,\"k1780\":1780,\"k1"
     "781\":1781,\"k1782\":1782,\"k1783\":1783,\"k1784\":1784,\"k1785"
     "\":1785,\"k1786\":1786,\"k1787\":1787,\"k1788\":1788,\"k1789\":1"
     "789,\"k1790\":1790,\"k1791\":1791,\"k1792\":1792,\"k1793\":1793,"
     "\"k1794\":1794,\"k1795\":1795,\"k1796\":1796,\"k1797\":1797,\"k1"
     "798\":1798,\"k1799\":1799,\"k1800\":1800,\"k1801\":1801,\"k1802"
     "\":1802,\"k1803\":1803,\"k1804\":1804,\"k1805\":1805,\"k1806\":1"
     "806,\"k1807\":1807,\"k1808\":1808,\"k1809\":1809,\"k1810\":1810,"
     "\"k1811\":1811,\"k1812\":1812,\"k1813\":1813,\"k1814\":1814,\"k1"
     "815\":1815,\"k1816\":1816,\"k1817\":1817,\"k1818\":1818,\"k1819"
     "\":1819,\"k1820\":1820,\"k1821\":1821,\"k1822\":1822,\"k1823\":1"
     "823,\"k1824\":1824,\"k1825\":1825,\"k1826\":1826,\"k1827\":1827,"
     "\"k1828\":1828,\"k1829\":1829,\"k1830\":1830,\"k1831\":1831,\"k1"
     "832\":1832,\"k1833\":1833,\"k1834\":1834,\"k1835\":1835,\"k1836"
     "\":1836,\"k1837\":1837,\"k1838\":1838,\"k1839\":1839,\"k1840\":1"
     "840,\"k1841\":1841,\"k1842\":1842,\"k1843\":1843,\"k1844\":1844,"
     "\"k1845\":1845,\"k1846\":1846,\"k1847\":1847,\"k1848\":1848,\"k1"
     "849\":1849,\"k1850\":1850,\"k1851\":1851,\"k1852\":1852,\"k1853"
     "\":1853,\"k1854\":1854,\"k1855\":1855,\"k1856\":1856,\"k1857\":1"
     "857,\"k1858\":1858,\"k1859\":1859,\"k1860\":1860,\"k1861\":1861,"
     "\"k1862\":1862,\"k1863\":1863,\"k1864\":1864,\"k1865\":1865,\"k1"
     "866\":1866,\"k1867\":1867,\"k1868\":1868,\"k1869\":1869,\"k1870"
     "\":1870,\"k1871\":1871,\"k1872\":1872,\"k1873\":1873,\"k1874\":1"
     "874,\"k1875\":1875,\"k1876\":1876,\"k1877\":1877,\"k1878\":1878,"
     "\"k1879\":1879,\"k1880\":1880,\"k1881\":1881,\"k1882\":1882,\"k1"
     "883\":1883,\"k1884\":1884,\"k1885\":1885,\"k1886\":1886,\"k1887"
     "\":1887,\"k1888\":1888,\"k1889\":1889,\"k1890\":1890,\"k1891\":1"
     "891,\"k1892\":1892,\"k1893\":1893,\"k1894\":1894,\"k1895\":1895,"
     "\"k1896\":1896,\"k1897\":1897,\"k1898\":1898,\"k1899\":1899,\"k1"
     "900\":1900,\"k1901\":1901,\"k1902\":1902,\"k1903\":1903,\"k1904"
     "\":1904,\"k1905\":1905,\"k1906\":1906,\"k1907\":1907,\"k1908\":1"
     "908,\"k1909\":1909,\"k1910\":1910,\"k1911\":1911,\"k1912\":1912,"
     "\"k1913\":1913,\"k1914\":1914,\"k1915\":1915,\"k1916\":1916,\"k1"
     "917\":1917,\"k1918\":1918,\"k1919\":1919,\"k1920\":1920,\"k1921"
     "\":1921,\"k1922\":1922,\"k1923\":1923,\"k1924\":1924,\"k1925\":1"
     "925,\"k1926\":1926,\"k1927\":1927,\"k1928\":1928,\"k1929\":1929,"
     "\"k1930\":1930,\"k1931\":1931,\"k1932\":1932,\"k1933\":1933,\"k1"
     "934\":1934,\"k1935\":1935,\"k1936\":1936,\"k1937\":1937,\"k1938"
     "\":1938,\"k1939\":1939,\"k1940\":1940,\"k1941\":1941,\"k1942\":1"
     "942,\"k1943\":1943,\"k1944\":1944,\"k1945\":1945,\"k1946\":1946,"
     "\"k1947\":1947,\"k1948\":1948,\"k1949\":1949,\"k1950\":1950,\"k1"
     "951\":1951,\"k1952\":1952,\"k1953\":1953,\"k1954\":1954,\"k1955"
     "\":1955,\"k1956\":1956,\"k1957\":1957,\"k1958\":1958,\"k1959\":1"
     "959,\"k1960\":1960,\"k1961\":1961,\"k1962\":1962,\"k1963\":1963,"
     "\"k1964\":1964,\"k1965\":1965,\"k1966\":1966,\"k1967\":1967,\"k1"
     "968\":1968,\"k1969\":1969,\"k1970\":1970,\"k1971\":1971,\"k1972"
     "\":1972,\"k1973\":1973,\"k1974\":1974,\"k1975\":1975,\"k1976\":1"
     "976,\"k1977\":1977,\"k1978\":1978,\"k1979\":1979,\"k1980\":1980,"
     "\"k1981\":1981,\"k1982\":1982,\"k1983\":1983,\"k1984\":1984,\"k1"
     "985\":1985,\"k1986\":1986,\"k1987\":1987,\"k1988\":1988,\"k1989"
     "\":1989,\"k1990\":1990,\"k1991\":1991,\"k1992\":1992,\"k1993\":1"
     "993,\"k1994\":1994,\"k1995\":1995,\"k1996\":1996,\"k1997\":1997,"
     "\"k1998\":1998,\"k1999\":1999}",
     true, "{\"k0000\":0,\"k0001\":1,\"k0002\":2,\"k0003\":3,\"k0004\":4,\"k"
        "0005\":5,\"k0006\":6,\"k0007\":7,\"k0008\":8,\"k0009\":9,\"k0010"
        "\":10,\"k0011\":11,\"k0012\":12,\"k0013\":13,\"k0014\":14,\"k001"
        "5\":15,\"k0016\":16,\"k0017\":17,\"k0018\":18,\"k0019\":19,\"k00"
        "20\":20,\"k0021\":21,\"k0022\":22,\"k0023\":23,\"k0024\":24,\"k0"
        "025\":25,\"k0026\":26,\"k0027\":27,\"k0028\":28,\"k0029\":29,\"k"
        "0030\":30,\"k0031\":31,\"k0032\":32,\"k0033\":33,\"k0034\":34,\""
        "k0035\":35,\"k0036\":36,\"k0037\":37,\"k0038\":38,\"k0039\":39,"
        "\"k0040\":40,\"k0041\":41,\"k0042\":42,\"k0043\":43,\"k0044\":44"
        ",\"k0045\":45,\"k0046\":46,\"k0047\":47,\"k0048\":48,\"k0049\":4"
        "9,\"k0050\":50,\"k0051\":51,\"k0052\":52,\"k0053\":53,\"k0054\":"
        "54,\"k0055\":55,\"k0056\":56,\"k0057\":57,\"k0058\":58,\"k0059\""
        ":59,\"k0060\":60,\"k0061\":61,\"k0062\":62,\"k0063\":63,\"k0064"
        "\":64,\"k0065\":65,\"k0066\":66,\"k0067\":67,\"k0068\":68,\"k006"
        "9\":69,\"k0070\":70,\"k0071\":71,\"k0072\":72,\"k0073\":73,\"k00"
        "74\":74,\"k0075\":75,\"k0076\":76,\"k0077\":77,\"k0078\":78,\"k0"
        "079\":79,\"k0080\":80,\"k0081\":81,\"k0082\":82,\"k0083\":83,\"k"
        "0084\":84,\"k0085\":85,\"k0086\":86,\"k0087\":87,\"k0088\":88,\""
        "k0089\":89,\"k0090\":90,\"k0091\":91,\"k0092\":92,\"k0093\":93,"
        "\"k0094\":94,\"k0095\":95,\"k0096\":96,\"k0097\":97,\"k0098\":98"
        ",\"k0099\":99,\"k0100\":100,\"k0101\":101,\"k0102\":102,\"k0103"
        "\":103,\"k0104\":104,\"k0105\":105,\"k0106\":106,\"k0107\":107,"
        "\"k0108\":108,\"k0109\":109,\"k0110\":110,\"k0111\":111,\"k0112"
        "\":112,\"k0113\":113,\"k0114\":114,\"k0115\":115,\"k0116\":116,"
        "\"k0117\":117,\"k0118\":118,\"k0119\":119,\"k0120\":120,\"k0121"
        "\":121,\"k0122\":122,\"k0123\":123,\"k0124\":124,\"k0125\":125,"
        "\"k0126\":126,\"k0127\":127,\"k0128\":128,\"k0129\":129,\"k0130"
        "\":130,\"k0131\":131,\"k0132\":132,\"k0133\":133,\"k0134\":134,"
        "\"k0135\":135,\"k0136\":136,\"k0137\":137,\"k0138\":138,\"k0139"
        "\":139,\"k0140\":140,\"k0141\":141,\"k0142\":142,\"k0143\":143,"
        "\"k0144\":144,\"k0145\":145,\"k0146\":146,\"k0147\":147,\"k0148"
        "\":148,\"k0149\":149,\"k0150\":150,\"k0151\":151,\"k0152\":152,"
        "\"k0153\":153,\"k0154\":154,\"k0155\":155,\"k0156\":156,\"k0157"
        "\":157,\"k0158\":158,\"k0159\":159,\"k0160\":160,\"k0161\":161,"
        "\"k0162\":162,\"k0163\":163,\"k0164\":164,\"k0165\":165,\"k0166"
        "\":166,\"k0167\":167,\"k0168\":168,\"k0169\":169,\"k0170\":170,"
        "\"k0171\":171,\"k0172\":172,\"k0173\":173,\"k0174\":174,\"k0175"
        "\":175,\"k0176\":176,\"k0177\":177,\"k0178\":178,\"k0179\":179,"
        "\"k0180\":180,\"k0181\":181,\"k0182\":182,\"k0183\":183,\"k0184"
        "\":184,\"k0185\":185,\"k0186\":186,\"k0187\":187,\"k0188\":188,"
        "\"k0189\":189,\"k0190\":190,\"k0191\":191,\"k0192\":192,\"k0193"
        "\":193,\"k0194\":194,\"k0195\":195,\"k0196\":196,\"k0197\":197,"
        "\"k0198\":198,\"k0199\":199,\"k0200\":200,\"k0201\":201,\"k0202"
        "\":202,\"k0203\":203,\"k0204\":204,\"k0205\":205,\"k0206\":206,"
        "\"k0207\":207,\"k0208\":208,\"k0209\":209,\"k0210\":210,\"k0211"
        "\":211,\"k0212\":212,\"k0213\":213,\"k0214\":214,\"k0215\":215,"
        "\"k0216\":216,\"k0217\":217,\"k0218\":218,\"k0219\":219,\"k0220"
        "\":220,\"k0221\":221,\"k0222\":222,\"k0223\":223,\"k0224\":224,"
        "\"k0225\":225,\"k0226\":226,\"k0227\":227,\"k0228\":228,\"k0229"
        "\":229,\"k0230\":230,\"k0231\":231,\"k0232\":232,\"k0233\":233,"
        "\"k0234\":234,\"k0235\":235,\"k0236\":236,\"k0237\":237,\"k0238"
        "\":238,\"k0239\":239,\"k0240\":240,\"k0241\":241,\"k0242\":242,"
        "\"k0243\":243,\"k0244\":244,\"k0245\":245,\"k0246\":246,\"k0247"
        "\":247,\"k0248\":248,\"k0249\":249,\"k0250\":250,\"k0251\":251,"
        "\"k0252\":252,\"k0253\":253,\"k0254\":254,\"k0255\":255,\"k0256"
        "\":256,\"k0257\":257,\"k0258\":258,\"k0259\":259,\"k0260\":260,"
        "\"k0261\":261,\"k0262\":262,\"k0263\":263,\"k0264\":264,\"k0265"
        "\":265,\"k0266\":266,\"k0267\":267,\"k0268\":268,\"k0269\":269,"
        "\"k0270\":270,\"k0271\":271,\"k0272\":272,\"k0273\":273,\"k0274"
        "\":274,\"k0275\":275,\"k0276\":276,\"k0277\":277,\"k0278\":278,"
        "\"k0279\":279,\"k0280\":280,\"k0281\":281,\"k0282\":282,\"k0283"
        "\":283,\"k0284\":284,\"k0285\":285,\"k0286\":286,\"k0287\":287,"
        "\"k0288\":288,\"k0289\":289,\"k0290\":290,\"k0291\":291,\"k0292"
        "\":292,\"k0293\":293,\"k0294\":294,\"k0295\":295,\"k0296\":296,"
        "\"k0297\":297,\"k0298\":298,\"k0299\":299,\"k0300\":300,\"k0301"
        "\":301,\"k0302\":302,\"k0303\":303,\"k0304\":304,\"k0305\":305,"
        "\"k0306\":306,\"k0307\":307,\"k0308\":308,\"k0309\":309,\"k0310"
        "\":310,\"k0311\":311,\"k0312\":312,\"k0313\":313,\"k0314\":314,"
        "\"k0315\":315,\"k0316\":316,\"k0317\":317,\"k0318\":318,\"k0319"
        "\":319,\"k0320\":320,\"k0321\":321,\"k0322\":322,\"k0323\":323,"
        "\"k0324\":324,\"k0325\":325,\"k0326\":326,\"k0327\":327,\"k0328"
        "\":328,\"k0329\":329,\"k0330\":330,\"k0331\":331,\"k0332\":332,"
        "\"k0333\":333,\"k0334\":334,\"k0335\":335,\"k0336\":336,\"k0337"
        "\":337,\"k0338\":338,\"k0339\":339,\"k0340\":340,\"k0341\":341,"
        "\"k0342\":342,\"k0343\":343,\"k0344\":344,\"k0345\":345,\"k0346"
        "\":346,\"k0347\":347,\"k0348\":348,\"k0349\":349,\"k0350\":350,"
        "\"k0351\":351,\"k0352\":352,\"k0353\":353,\"k0354\":354,\"k0355"
        "\":355,\"k0356\":356,\"k0357\":357,\"k0358\":358,\"k0359\":359,"
        "\"k0360\":360,\"k0361\":361,\"k0362\":362,\"k0363\":363,\"k0364"
        "\":364,\"k0365\":365,\"k0366\":366,\"k0367\":367,\"k0368\":368,"
        "\"k0369\":369,\"k0370\":370,\"k0371\":371,\"k0372\":372,\"k0373"
        "\":373,\"k0374\":374,\"k0375\":375,\"k0376\":376,\"k0377\":377,"
        "\"k0378\":378,\"k0379\":379,\"k0380\":380,\"k0381\":381,\"k0382"
        "\":382,\"k0383\":383,\"k0384\":384,\"k0385\":385,\"k0386\":386,"
        "\"k0387\":387,\"k0388\":388,\"k0389\":389,\"k0390\":390,\"k0391"
        "\":391,\"k0392\":392,\"k0393\":393,\"k0394\":394,\"k0395\":395,"
        "\"k0396\":396,\"k0397\":397,\"k0398\":398,\"k0399\":399,\"k0400"
        "\":400,\"k0401\":401,\"k0402\":402,\"k0403\":403,\"k0404\":404,"
        "\"k0405\":405,\"k0406\":406,\"k0407\":407,\"k0408\":408,\"k0409"
        "\":409,\"k0410\":410,\"k0411\":411,\"k0412\":412,\"k0413\":413,"
        "\"k0414\":414,\"k0415\":415,\"k0416\":416,\"k0417\":417,\"k0418"
        "\":418,\"k0419\":419,\"k0420\":420,\"k0421\":421,\"k0422\":422,"
        "\"k0423\":423,\"k0424\":424,\"k0425\":425,\"k0426\":426,\"k0427"
        "\":427,\"k0428\":428,\"k0429\":429,\"k0430\":430,\"k0431\":431,"
        "\"k0432\":432,\"k0433\":433,\"k0434\":434,\"k0435\":435,\"k0436"
        "\":436,\"k0437\":437,\"k0438\":438,\"k0439\":439,\"k0440\":440,"
        "\"k0441\":441,\"k0442\":442,\"k0443\":443,\"k0444\":444,\"k0445"
        "\":445,\"k0446\":446,\"k0447\":447,\"k0448\":448,\"k0449\":449,"
        "\"k0450\":450,\"k0451\":451,\"k0452\":452,\"k0453\":453,\"k0454"
        "\":454,\"k0455\":455,\"k0456\":456,\"k0457\":457,\"k0458\":458,"
        "\"k0459\":459,\"k0460\":460,\"k0461\":461,\"k0462\":462,\"k0463"
        "\":463,\"k0464\":464,\"k0465\":465,\"k0466\":466,\"k0467\":467,"
        "\"k0468\":468,\"k0469\":469,\"k0470\":470,\"k0471\":471,\"k0472"
        "\":472,\"k0473\":473,\"k0474\":474,\"k0475\":475,\"k0476\":476,"
        "\"k0477\":477,\"k0478\":478,\"k0479\":479,\"k0480\":480,\"k0481"
        "\":481,\"k0482\":482,\"k0483\":483,\"k0484\":484,\"k0485\":485,"
        "\"k0486\":486,\"k0487\":487,\"k0488\":488,\"k0489\":489,\"k0490"
        "\":490,\"k0491\":491,\"k0492\":492,\"k0493\":493,\"k0494\":494,"
        "\"k0495\":495,\"k0496\":496,\"k0497\":497,\"k0498\":498,\"k0499"
        "\":499,\"k0500\":500,\"k0501\":501,\"k0502\":502,\"k0503\":503,"
        "\"k0504\":504,\"k0505\":505,\"k0506\":506,\"k0507\":507,\"k0508"
        "\":508,\"k0509\":509,\"k0510\":510,\"k0511\":511,\"k0512\":512,"
        "\"k0513\":513,\"k0514\":514,\"k0515\":515,\"k0516\":516,\"k0517"
        "\":517,\"k0518\":518,\"k0519\":519,\"k0520\":520,\"k0521\":521,"
        "\"k0522\":522,\"k0523\":523,\"k0524\":524,\"k0525\":525,\"k0526"
        "\":526,\"k0527\":527,\"k0528\":528,\"k0529\":529,\"k0530\":530,"
        "\"k0531\":531,\"k0532\":532,\"k0533\":533,\"k0534\":534,\"k0535"
        "\":535,\"k0536\":536,\"k0537\":537,\"k0538\":538,\"k0539\":539,"
        "\"k0540\":540,\"k0541\":541,\"k0542\":542,\"k0543\":543,\"k0544"
        "\":544,\"k0545\":545,\"k0546\":546,\"k0547\":547,\"k0548\":548,"
        "\"k0549\":549,\"k0550\":550,\"k0551\":551,\"k0552\":552,\"k0553"
        "\":553,\"k0554\":554,\"k0555\":555,\"k0556\":556,\"k0557\":557,"
        "\"k0558\":558,\"k0559\":559,\"k0560\":560,\"k0561\":561,\"k0562"
        "\":562,\"k0563\":563,\"k0564\":564,\"k0565\":565,\"k0566\":566,"
        "\"k0567\":567,\"k0568\":568,\"k0569\":569,\"k0570\":570,\"k0571"
        "\":571,\"k0572\":572,\"k0573\":573,\"k0574\":574,\"k0575\":575,"
        "\"k0576\":576,\"k0577\":577,\"k0578\":578,\"k0579\":579,\"k0580"
        "\":580,\"k0581\":581,\"k0582\":582,\"k0583\":583,\"k0584\":584,"
        "\"k0585\":585,\"k0586\":586,\"k0587\":587,\"k0588\":588,\"k0589"
        "\":589,\"k0590\":590,\"k0591\":591,\"k0592\":592,\"k0593\":593,"
        "\"k0594\":594,\"k0595\":595,\"k0596\":596,\"k0597\":597,\"k0598"
        "\":598,\"k0599\":599,\"k0600\":600,\"k0601\":601,\"k0602\":602,"
        "\"k0603\":603,\"k0604\":604,\"k0605\":605,\"k0606\":606,\"k0607"
        "\":607,\"k0608\":608,\"k0609\":609,\"k0610\":610,\"k0611\":611,"
        "\"k0612\":612,\"k0613\":613,\"k0614\":614,\"k0615\":615,\"k0616"
        "\":616,\"k0617\":617,\"k0618\":618,\"k0619\":619,\"k0620\":620,"
        "\"k0621\":621,\"k0622\":622,\"k0623\":623,\"k0624\":624,\"k0625"
        "\":625,\"k0626\":626,\"k0627\":627,\"k0628\":628,\"k0629\":629,"
        "\"k0630\":630,\"k0631\":631,\"k0632\":632,\"k0633\":633,\"k0634"
        "\":634,\"k0635\":635,\"k0636\":636,\"k0637\":637,\"k0638\":638,"
        "\"k0639\":639,\"k0640\":640,\"k0641\":641,\"k0642\":642,\"k0643"
        "\":643,\"k0644\":644,\"k0645\":645,\"k0646\":646,\"k0647\":647,"
        "\"k0648\":648,\"k0649\":649,\"k0650\":650,\"k0651\":651,\"k0652"
        "\":652,\"k0653\":653,\"k0654\":654,\"k0655\":655,\"k0656\":656,"
        "\"k0657\":657,\"k0658\":658,\"k0659\":659,\"k0660\":660,\"k0661"
        "\":661,\"k0662\":662,\"k0663\":663,\"k0664\":664,\"k0665\":665,"
        "\"k0666\":666,\"k0667\":667,\"k0668\":668,\"k0669\":669,\"k0670"
        "\":670,\"k0671\":671,\"k0672\":672,\"k0673\":673,\"k0674\":674,"
        "\"k0675\":675,\"k0676\":676,\"k0677\":677,\"k0678\":678,\"k0679"
        "\":679,\"k0680\":680,\"k0681\":681,\"k0682\":682,\"k0683\":683,"
        "\"k0684\":684,\"k0685\":685,\"k0686\":686,\"k0687\":687,\"k0688"
        "\":688,\"k0689\":689,\"k0690\":690,\"k0691\":691,\"k0692\":692,"
        "\"k0693\":693,\"k0694\":694,\"k0695\":695,\"k0696\":696,\"k0697"
        "\":697,\"k0698\":698,\"k0699\":699,\"k0700\":700,\"k0701\":701,"
        "\"k0702\":702,\"k0703\":703,\"k0704\":704,\"k0705\":705,\"k0706"
        "\":706,\"k0707\":707,\"k0708\":708,\"k0709\":709,\"k0710\":710,"
        "\"k0711\":711,\"k0712\":712,\"k0713\":713,\"k0714\":714,\"k0715"
        "\":715,\"k0716\":716,\"k0717\":717,\"k0718\":718,\"k0719\":719,"
        "\"k0720\":720,\"k0721\":721,\"k0722\":722,\"k0723\":723,\"k0724"
        "\":724,\"k0725\":725,\"k0726\":726,\"k0727\":727,\"k0728\":728,"
        "\"k0729\":729,\"k0730\":730,\"k0731\":731,\"k0732\":732,\"k0733"
        "\":733,\"k0734\":734,\"k0735\":735,\"k0736\":736,\"k0737\":737,"
        "\"k0738\":738,\"k0739\":739,\"k0740\":740,\"k0741\":741,\"k0742"
        "\":742,\"k0743\":743,\"k0744\":744,\"k0745\":745,\"k0746\":746,"
        "\"k0747\":747,\"k0748\":748,\"k0749\":749,\"k0750\":750,\"k0751"
        "\":751,\"k0752\":752,\"k0753\":753,\"k0754\":754,\"k0755\":755,"
        "\"k0756\":756,\"k0757\":757,\"k0758\":758,\"k0759\":759,\"k0760"
        "\":760,\"k0761\":761,\"k0762\":762,\"k0763\":763,\"k0764\":764,"
        "\"k0765\":765,\"k0766\":766,\"k0767\":767,\"k0768\":768,\"k0769"
        "\":769,\"k0770\":770,\"k0771\":771,\"k0772\":772,\"k0773\":773,"
        "\"k0774\":774,\"k0775\":775,\"k0776\":776,\"k0777\":777,\"k0778"
        "\":778,\"k0779\":779,\"k0780\":780,\"k0781\":781,\"k0782\":782,"
        "\"k0783\":783,\"k0784\":784,\"k0785\":785,\"k0786\":786,\"k0787"
        "\":787,\"k0788\":788,\"k0789\":789,\"k0790\":790,\"k0791\":791,"
        "\"k0792\":792,\"k0793\":793,\"k0794\":794,\"k0795\":795,\"k0796"
        "\":796,\"k0797\":797,\"k0798\":798,\"k0799\":799,\"k0800\":800,"
        "\"k0801\":801,\"k0802\":802,\"k0803\":803,\"k0804\":804,\"k0805"
        "\":805,\"k0806\":806,\"k0807\":807,\"k0808\":808,\"k0809\":809,"
        "\"k0810\":810,\"k0811\":811,\"k0812\":812,\"k0813\":813,\"k0814"
        "\":814,\"k0815\":815,\"k0816\":816,\"k0817\":817,\"k0818\":818,"
        "\"k0819\":819,\"k0820\":820,\"k0821\":821,\"k0822\":822,\"k0823"
        "\":823,\"k0824\":824,\"k0825\":825,\"k0826\":826,\"k0827\":827,"
        "\"k0828\":828,\"k0829\":829,\"k0830\":830,\"k0831\":831,\"k0832"
        "\":832,\"k0833\":833,\"k0834\":834,\"k0835\":835,\"k0836\":836,"
        "\"k0837\":837,\"k0838\":838,\"k0839\":839,\"k0840\":840,\"k0841"
        "\":841,\"k0842\":842,\"k0843\":843,\"k0844\":844,\"k0845\":845,"
        "\"k0846\":846,\"k0847\":847,\"k0848\":848,\"k0849\":849,\"k0850"
        "\":850,\"k0851\":851,\"k0852\":852,\"k0853\":853,\"k0854\":854,"
        "\"k0855\":855,\"k0856\":856,\"k0857\":857,\"k0858\":858,\"k0859"
        "\":859,\"k0860\":860,\"k0861\":861,\"k0862\":862,\"k0863\":863,"
        "\"k0864\":864,\"k0865\":865,\"k0866\":866,\"k0867\":867,\"k0868"
        "\":868,\"k0869\":869,\"k0870\":870,\"k0871\":871,\"k0872\":872,"
        "\"k0873\":873,\"k0874\":874,\"k0875\":875,\"k0876\":876,\"k0877"
        "\":877,\"k0878\":878,\"k0879\":879,\"k0880\":880,\"k0881\":881,"
        "\"k0882\":882,\"k0883\":883,\"k0884\":884,\"k0885\":885,\"k0886"
        "\":886,\"k0887\":887,\"k0888\":888,\"k0889\":889,\"k0890\":890,"
        "\"k0891\":891,\"k0892\":892,\"k0893\":893,\"k0894\":894,\"k0895"
        "\":895,\"k0896\":896,\"k0897\":897,\"k0898\":898,\"k0899\":899,"
        "\"k0900\":900,\"k0901\":901,\"k0902\":902,\"k0903\":903,\"k0904"
        "\":904,\"k0905\":905,\"k0906\":906,\"k0907\":907,\"k0908\":908,"
        "\"k0909\":909,\"k0910\":910,\"k0911\":911,\"k0912\":912,\"k0913"
        "\":913,\"k0914\":914,\"k0915\":915,\"k0916\":916,\"k0917\":917,"
        "\"k0918\":918,\"k0919\":919,\"k0920\":920,\"k0921\":921,\"k0922"
        "\":922,\"k0923\":923,\"k0924\":924,\"k0925\":925,\"k0926\":926,"
        "\"k0927\":927,\"k0928\":928,\"k0929\":929,\"k0930\":930,\"k0931"
        "\":931,\"k0932\":932,\"k0933\":933,\"k0934\":934,\"k0935\":935,"
        "\"k0936\":936,\"k0937\":937,\"k0938\":938,\"k0939\":939,\"k0940"
        "\":940,\"k0941\":941,\"k0942\":942,\"k0943\":943,\"k0944\":944,"
        "\"k0945\":945,\"k0946\":946,\"k0947\":947,\"k0948\":948,\"k0949"
        "\":949,\"k0950\":950,\"k0951\":951,\"k0952\":952,\"k0953\":953,"
        "\"k0954\":954,\"k0955\":955,\"k0956\":956,\"k0957\":957,\"k0958"
        "\":958,\"k0959\":959,\"k0960\":960,\"k0961\":961,\"k0962\":962,"
        "\"k0963\":963,\"k0964\":964,\"k0965\":965,\"k0966\":966,\"k0967"
        "\":967,\"k0968\":968,\"k0969\":969,\"k0970\":970,\"k0971\":971,"
        "\"k0972\":972,\"k0973\":973,\"k0974\":974,\"k0975\":975,\"k0976"
        "\":976,\"k0977\":977,\"k0978\":978,\"k0979\":979,\"k0980\":980,"
        "\"k0981\":981,\"k0982\":982,\"k0983\":983,\"k0984\":984,\"k0985"
        "\":985,\"k0986\":986,\"k0987\":987,\"k0988\":988,\"k0989\":989,"
        "\"k0990\":990,\"k0991\":991,\"k0992\":992,\"k0993\":993,\"k0994"
        "\":994,\"k0995\":995,\"k0996\":996,\"k0997\":997,\"k0998\":998,"
        "\"k0999\":999,\"k1000\":1000,\"k1001\":1001,\"k1002\":1002,\"k10"
        "03\":1003,\"k1004\":1004,\"k1005\":1005,\"k1006\":1006,\"k1007\""
        ":1007,\"k1008\":1008,\"k1009\":1009,\"k1010\":1010,\"k1011\":101"
        "1,\"k1012\":1012,\"k1013\":1013,\"k1014\":1014,\"k1015\":1015,\""
        "k1016\":1016,\"k1017\":1017,\"k1018\":1018,\"k1019\":1019,\"k102"
        "0\":1020,\"k1021\":1021,\"k1022\":1022,\"k1023\":1023,\"k1024\":"
        "1024,\"k1025\":1025,\"k1026\":1026,\"k1027\":1027,\"k1028\":1028"
        ",\"k1029\":1029,\"k1030\":1030,\"k1031\":1031,\"k1032\":1032,\"k"
        "1033\":1033,\"k1034\":1034,\"k1035\":1035,\"k1036\":1036,\"k1037"
        "\":1037,\"k1038\":1038,\"k1039\":1039,\"k1040\":1040,\"k1041\":1"
        "041,\"k1042\":1042,\"k1043\":1043,\"k1044\":1044,\"k1045\":1045,"
        "\"k1046\":1046,\"k1047\":1047,\"k1048\":1048,\"k1049\":1049,\"k1"
        "050\":1050,\"k1051\":1051,\"k1052\":1052,\"k1053\":1053,\"k1054"
        "\":1054,\"k1055\":1055,\"k1056\":1056,\"k1057\":1057,\"k1058\":1"
        "058,\"k1059\":1059,\"k1060\":1060,\"k1061\":1061,\"k1062\":1062,"
        "\"k1063\":1063,\"k1064\":1064,\"k1065\":1065,\"k1066\":1066,\"k1"
        "067\":1067,\"k1068\":1068,\"k1069\":1069,\"k1070\":1070,\"k1071"
        "\":1071,\"k1072\":1072,\"k1073\":1073,\"k1074\":1074,\"k1075\":1"
        "075,\"k1076\":1076,\"k1077\":1077,\"k1078\":1078,\"k1079\":1079,"
        "\"k1080\":1080,\"k1081\":1081,\"k1082\":1082,\"k1083\":1083,\"k1"
        "084\":1084,\"k1085\":1085,\"k1086\":1086,\"k1087\":1087,\"k1088"
        "\":1088,\"k1089\":1089,\"k1090\":1090,\"k1091\":1091,\"k1092\":1"
        "092,\"k1093\":1093,\"k1094\":1094,\"k1095\":1095,\"k1096\":1096,"
        "\"k1097\":1097,\"k1098\":1098,\"k1099\":1099,\"k1100\":1100,\"k1"
        "101\":1101,\"k1102\":1102,\"k1103\":1103,\"k1104\":1104,\"k1105"
        "\":1105,\"k1106\":1106,\"k1107\":1107,\"k1108\":1108,\"k1109\":1"
        "109,\"k1110\":1110,\"k1111\":1111,\"k1112\":1112,\"k1113\":1113,"
        "\"k1114\":1114,\"k1115\":1115,\"k1116\":1116,\"k1117\":1117,\"k1"
        "118\":1118,\"k1119\":1119,\"k1120\":1120,\"k1121\":1121,\"k1122"
        "\":1122,\"k1123\":1123,\"k1124\":1124,\"k1125\":1125,\"k1126\":1"
        "126,\"k1127\":1127,\"k1128\":1128,\"k1129\":1129,\"k1130\":1130,"
        "\"k1131\":1131,\"k1132\":1132,\"k1133\":1133,\"k1134\":1134,\"k1"
        "135\":1135,\"k1136\":1136,\"k1137\":1137,\"k1138\":1138,\"k1139"
        "\":1139,\"k1140\":1140,\"k1141\":1141,\"k1142\":1142,\"k1143\":1"
        "143,\"k1144\":1144,\"k1145\":1145,\"k1146\":1146,\"k1147\":1147,"
        "\"k1148\":1148,\"k1149\":1149,\"k1150\":1150,\"k1151\":1151,\"k1"
        "152\":1152,\"k1153\":1153,\"k1154\":1154,\"k1155\":1155,\"k1156"
        "\":1156,\"k1157\":1157,\"k1158\":1158,\"k1159\":1159,\"k1160\":1"
        "160,\"k1161\":1161,\"k1162\":1162,\"k1163\":1163,\"k1164\":1164,"
        "\"k1165\":1165,\"k1166\":1166,\"k1167\":1167,\"k1168\":1168,\"k1"
        "169\":1169,\"k1170\":1170,\"k1171\":1171,\"k1172\":1172,\"k1173"
        "\":1173,\"k1174\":1174,\"k1175\":1175,\"k1176\":1176,\"k1177\":1"
        "177,\"k1178\":1178,\"k1179\":1179,\"k1180\":1180,\"k1181\":1181,"
        "\"k1182\":1182,\"k1183\":1183,\"k1184\":1184,\"k1185\":1185,\"k1"
        "186\":1186,\"k1187\":1187,\"k1188\":1188,\"k1189\":1189,\"k1190"
        "\":1190,\"k1191\":1191,\"k1192\":1192,\"k1193\":1193,\"k1194\":1"
        "194,\"k1195\":1195,\"k1196\":1196,\"k1197\":1197,\"k1198\":1198,"
        "\"k1199\":1199,\"k1200\":1200,\"k1201\":1201,\"k1202\":1202,\"k1"
        "203\":1203,\"k1204\":1204,\"k1205\":1205,\"k1206\":1206,\"k1207"
        "\":1207,\"k1208\":1208,\"k1209\":1209,\"k1210\":1210,\"k1211\":1"
        "211,\"k1212\":1212,\"k1213\":1213,\"k1214\":1214,\"k1215\":1215,"
        "\"k1216\":1216,\"k1217\":1217,\"k1218\":1218,\"k1219\":1219,\"k1"
        "220\":1220,\"k1221\":1221,\"k1222\":1222,\"k1223\":1223,\"k1224"
        "\":1224,\"k1225\":1225,\"k1226\":1226,\"k1227\":1227,\"k1228\":1"
        "228,\"k1229\":1229,\"k1230\":1230,\"k1231\":1231,\"k1232\":1232,"
        "\"k1233\":1233,\"k1234\":1234,\"k1235\":1235,\"k1236\":1236,\"k1"
        "237\":1237,\"k1238\":1238,\"k1239\":1239,\"k1240\":1240,\"k1241"
        "\":1241,\"k1242\":1242,\"k1243\":1243,\"k1244\":1244,\"k1245\":1"
        "245,\"k1246\":1246,\"k1247\":1247,\"k1248\":1248,\"k1249\":1249,"
        "\"k1250\":1250,\"k1251\":1251,\"k1252\":1252,\"k1253\":1253,\"k1"
        "254\":1254,\"k1255\":1255,\"k1256\":1256,\"k1257\":1257,\"k1258"
        "\":1258,\"k1259\":1259,\"k1260\":1260,\"k1261\":1261,\"k1262\":1"
        "262,\"k1263\":1263,\"k1264\":1264,\"k1265\":1265,\"k1266\":1266,"
        "\"k1267\":1267,\"k1268\":1268,\"k1269\":1269,\"k1270\":1270,\"k1"
        "271\":1271,\"k1272\":1272,\"k1273\":1273,\"k1274\":1274,\"k1275"
        "\":1275,\"k1276\":1276,\"k1277\":1277,\"k1278\":1278,\"k1279\":1"
        "279,\"k1280\":1280,\"k1281\":1281,\"k1282\":1282,\"k1283\":1283,"
        "\"k1284\":1284,\"k1285\":1285,\"k1286\":1286,\"k1287\":1287,\"k1"
        "288\":1288,\"k1289\":1289,\"k1290\":1290,\"k1291\":1291,\"k1292"
        "\":1292,\"k1293\":1293,\"k1294\":1294,\"k1295\":1295,\"k1296\":1"
        "296,\"k1297\":1297,\"k1298\":1298,\"k1299\":1299,\"k1300\":1300,"
        "\"k1301\":1301,\"k1302\":1302,\"k1303\":1303,\"k1304\":1304,\"k1"
        "305\":1305,\"k1306\":1306,\"k1307\":1307,\"k1308\":1308,\"k1309"
        "\":1309,\"k1310\":1310,\"k1311\":1311,\"k1312\":1312,\"k1313\":1"
        "313,\"k1314\":1314,\"k1315\":1315,\"k1316\":1316,\"k1317\":1317,"
        "\"k1318\":1318,\"k1319\":1319,\"k1320\":1320,\"k1321\":1321,\"k1"
        "322\":1322,\"k1323\":1323,\"k1324\":1324,\"k1325\":1325,\"k1326"
        "\":1326,\"k1327\":1327,\"k1328\":1328,\"k1329\":1329,\"k1330\":1"
        "330,\"k1331\":1331,\"k1332\":1332,\"k1333\":1333,\"k1334\":1334,"
        "\"k1335\":1335,\"k1336\":1336,\"k1337\":1337,\"k1338\":1338,\"k1"
        "339\":1339,\"k1340\":1340,\"k1341\":1341,\"k1342\":1342,\"k1343"
        "\":1343,\"k1344\":1344,\"k1345\":1345,\"k1346\":1346,\"k1347\":1"
        "347,\"k1348\":1348,\"k1349\":1349,\"k1350\":1350,\"k1351\":1351,"
        "\"k1352\":1352,\"k1353\":1353,\"k1354\":1354,\"k1355\":1355,\"k1"
        "356\":1356,\"k1357\":1357,\"k1358\":1358,\"k1359\":1359,\"k1360"
        "\":1360,\"k1361\":1361,\"k1362\":1362,\"k1363\":1363,\"k1364\":1"
        "364,\"k1365\":1365,\"k1366\":1366,\"k1367\":1367,\"k1368\":1368,"
        "\"k1369\":1369,\"k1370\":1370,\"k1371\":1371,\"k1372\":1372,\"k1"
        "373\":1373,\"k1374\":1374,\"k1375\":1375,\"k1376\":1376,\"k1377"
        "\":1377,\"k1378\":1378,\"k1379\":1379,\"k1380\":1380,\"k1381\":1"
        "381,\"k1382\":1382,\"k1383\":1383,\"k1384\":1384,\"k1385\":1385,"
        "\"k1386\":1386,\"k1387\":1387,\"k1388\":1388,\"k1389\":1389,\"k1"
        "390\":1390,\"k1391\":1391,\"k1392\":1392,\"k1393\":1393,\"k1394"
        "\":1394,\"k1395\":1395,\"k1396\":1396,\"k1397\":1397,\"k1398\":1"
        "398,\"k1399\":1399,\"k1400\":1400,\"k1401\":1401,\"k1402\":1402,"
        "\"k1403\":1403,\"k1404\":1404,\"k1405\":1405,\"k1406\":1406,\"k1"
        "407\":1407,\"k1408\":1408,\"k1409\":1409,\"k1410\":1410,\"k1411"
        "\":1411,\"k1412\":1412,\"k1413\":1413,\"k1414\":1414,\"k1415\":1"
        "415,\"k1416\":1416,\"k1417\":1417,\"k1418\":1418,\"k1419\":1419,"
        "\"k1420\":1420,\"k1421\":1421,\"k1422\":1422,\"k1423\":1423,\"k1"
        "424\":1424,\"k1425\":1425,\"k1426\":1426,\"k1427\":1427,\"k1428"
        "\":1428,\"k1429\":1429,\"k1430\":1430,\"k1431\":1431,\"k1432\":1"
        "432,\"k1433\":1433,\"k1434\":1434,\"k1435\":1435,\"k1436\":1436,"
        "\"k1437\":1437,\"k1438\":1438,\"k1439\":1439,\"k1440\":1440,\"k1"
        "441\":1441,\"k1442\":1442,\"k1443\":1443,\"k1444\":1444,\"k1445"
        "\":1445,\"k1446\":1446,\"k1447\":1447,\"k1448\":1448,\"k1449\":1"
        "449,\"k1450\":1450,\"k1451\":1451,\"k1452\":1452,\"k1453\":1453,"
        "\"k1454\":1454,\"k1455\":1455,\"k1456\":1456,\"k1457\":1457,\"k1"
        "458\":1458,\"k1459\":1459,\"k1460\":1460,\"k1461\":1461,\"k1462"
        "\":1462,\"k1463\":1463,\"k1464\":1464,\"k1465\":1465,\"k1466\":1"
        "466,\"k1467\":1467,\"k1468\":1468,\"k1469\":1469,\"k1470\":1470,"
        "\"k1471\":1471,\"k1472\":1472,\"k1473\":1473,\"k1474\":1474,\"k1"
        "475\":1475,\"k1476\":1476,\"k1477\":1477,\"k1478\":1478,\"k1479"
        "\":1479,\"k1480\":1480,\"k1481\":1481,\"k1482\":1482,\"k1483\":1"
        "483,\"k1484\":1484,\"k1485\":1485,\"k1486\":1486,\"k1487\":1487,"
        "\"k1488\":1488,\"k1489\":1489,\"k1490\":1490,\"k1491\":1491,\"k1"
        "492\":1492,\"k1493\":1493,\"k1494\":1494,\"k1495\":1495,\"k1496"
        "\":1496,\"k1497\":1497,\"k1498\":1498,\"k1499\":1499,\"k1500\":1"
        "500,\"k1501\":1501,\"k1502\":1502,\"k1503\":1503,\"k1504\":1504,"
        "\"k1505\":1505,\"k1506\":1506,\"k1507\":1507,\"k1508\":1508,\"k1"
        "509\":1509,\"k1510\":1510,\"k1511\":1511,\"k1512\":1512,\"k1513"
        "\":1513,\"k1514\":1514,\"k1515\":1515,\"k1516\":1516,\"k1517\":1"
        "517,\"k1518\":1518,\"k1519\":1519,\"k1520\":1520,\"k1521\":1521,"
        "\"k1522\":1522,\"k1523\":1523,\"k1524\":1524,\"k1525\":1525,\"k1"
        "526\":1526,\"k1527\":1527,\"k1528\":1528,\"k1529\":1529,\"k1530"
        "\":1530,\"k1531\":1531,\"k1532\":1532,\"k1533\":1533,\"k1534\":1"
        "534,\"k1535\":1535,\"k1536\":1536,\"k1537\":1537,\"k1538\":1538,"
        "\"k1539\":1539,\"k1540\":1540,\"k1541\":1541,\"k1542\":1542,\"k1"
        "543\":1543,\"k1544\":1544,\"k1545\":1545,\"k1546\":1546,\"k1547"
        "\":1547,\"k1548\":1548,\"k1549\":1549,\"k1550\":1550,\"k1551\":1"
        "551,\"k1552\":1552,\"k1553\":1553,\"k1554\":1554,\"k1555\":1555,"
        "\"k1556\":1556,\"k1557\":1557,\"k1558\":1558,\"k1559\":1559,\"k1"
        "560\":1560,\"k1561\":1561,\"k1562\":1562,\"k1563\":1563,\"k1564"
        "\":1564,\"k1565\":1565,\"k1566\":1566,\"k1567\":1567,\"k1568\":1"
        "568,\"k1569\":1569,\"k1570\":1570,\"k1571\":1571,\"k1572\":1572,"
        "\"k1573\":1573,\"k1574\":1574,\"k1575\":1575,\"k1576\":1576,\"k1"
        "577\":1577,\"k1578\":1578,\"k1579\":1579,\"k1580\":1580,\"k1581"
        "\":1581,\"k1582\":1582,\"k1583\":1583,\"k1584\":1584,\"k1585\":1"
        "585,\"k1586\":1586,\"k1587\":1587,\"k1588\":1588,\"k1589\":1589,"
        "\"k1590\":1590,\"k1591\":1591,\"k1592\":1592,\"k1593\":1593,\"k1"
        "594\":1594,\"k1595\":1595,\"k1596\":1596,\"k1597\":1597,\"k1598"
        "\":1598,\"k1599\":1599,\"k1600\":1600,\"k1601\":1601,\"k1602\":1"
        "602,\"k1603\":1603,\"k1604\":1604,\"k1605\":1605,\"k1606\":1606,"
        "\"k1607\":1607,\"k1608\":1608,\"k1609\":1609,\"k1610\":1610,\"k1"
        "611\":1611,\"k1612\":1612,\"k1613\":1613,\"k1614\":1614,\"k1615"
        "\":1615,\"k1616\":1616,\"k1617\":1617,\"k1618\":1618,\"k1619\":1"
        "619,\"k1620\":1620,\"k1621\":1621,\"k1622\":1622,\"k1623\":1623,"
        "\"k1624\":1624,\"k1625\":1625,\"k1626\":1626,\"k1627\":1627,\"k1"
        "628\":1628,\"k1629\":1629,\"k1630\":1630,\"k1631\":1631,\"k1632"
        "\":1632,\"k1633\":1633,\"k1634\":1634,\"k1635\":1635,\"k1636\":1"
        "636,\"k1637\":1637,\"k1638\":1638,\"k1639\":1639,\"k1640\":1640,"
        "\"k1641\":1641,\"k1642\":1642,\"k1643\":1643,\"k1644\":1644,\"k1"
        "645\":1645,\"k1646\":1646,\"k1647\":1647,\"k1648\":1648,\"k1649"
        "\":1649,\"k1650\":1650,\"k1651\":1651,\"k1652\":1652,\"k1653\":1"
        "653,\"k1654\":1654,\"k1655\":1655,\"k1656\":1656,\"k1657\":1657,"
        "\"k1658\":1658,\"k1659\":1659,\"k1660\":1660,\"k1661\":1661,\"k1"
        "662\":1662,\"k1663\":1663,\"k1664\":1664,\"k1665\":1665,\"k1666"
        "\":1666,\"k1667\":1667,\"k1668\":1668,\"k1669\":1669,\"k1670\":1"
        "670,\"k1671\":1671,\"k1672\":1672,\"k1673\":1673,\"k1674\":1674,"
        "\"k1675\":1675,\"k1676\":1676,\"k1677\":1677,\"k1678\":1678,\"k1"
        "679\":1679,\"k1680\":1680,\"k1681\":1681,\"k1682\":1682,\"k1683"
        "\":1683,\"k1684\":1684,\"k1685\":1685,\"k1686\":1686,\"k1687\":1"
        "687,\"k1688\":1688,\"k1689\":1689,\"k1690\":1690,\"k1691\":1691,"
        "\"k1692\":1692,\"k1693\":1693,\"k1694\":1694,\"k1695\":1695,\"k1"
        "696\":1696,\"k1697\":1697,\"k1698\":1698,\"k1699\":1699,\"k1700"
        "\":1700,\"k1701\":1701,\"k1702\":1702,\"k1703\":1703,\"k1704\":1"
        "704,\"k1705\":1705,\"k1706\":1706,\"k1707\":1707,\"k1708\":1708,"
        "\"k1709\":1709,\"k1710\":1710,\"k1711\":1711,\"k1712\":1712,\"k1"
        "713\":1713,\"k1714\":1714,\"k1715\":1715,\"k1716\":1716,\"k1717"
        "\":1717,\"k1718\":1718,\"k1719\":1719,\"k1720\":1720,\"k1721\":1"
        "721,\"k1722\":1722,\"k1723\":1723,\"k1724\":1724,\"k1725\":1725,"
        "\"k1726\":1726,\"k1727\":1727,\"k1728\":1728,\"k1729\":1729,\"k1"
        "730\":1730,\"k1731\":1731,\"k1732\":1732,\"k1733\":1733,\"k1734"
        "\":1734,\"k1735\":1735,\"k1736\":1736,\"k1737\":1737,\"k1738\":1"
        "738,\"k1739\":1739,\"k1740\":1740,\"k1741\":1741,\"k1742\":1742,"
        "\"k1743\":1743,\"k1744\":1744,\"k1745\":1745,\"k1746\":1746,\"k1"
        "747\":1747,\"k1748\":1748,\"k1749\":1749,\"k1750\":1750,\"k1751"
        "\":1751,\"k1752\":1752,\"k1753\":1753,\"k1754\":1754,\"k1755\":1"
        "755,\"k1756\":1756,\"k1757\":1757,\"k1758\":1758,\"k1759\":1759,"
        "\"k1760\":1760,\"k1761\":1761,\"k1762\":1762,\"k1763\":1763,\"k1"
        "764\":1764,\"k1765\":1765,\"k1766\":1766,\"k1767\":1767,\"k1768"
        "\":1768,\"k1769\":1769,\"k1770\":1770,\"k1771\":1771,\"k1772\":1"
        "772,\"k1773\":1773,\"k1774\":1774,\"k1775\":1775,\"k1776\":1776,"
        "\"k1777\":1777,\"k1778\":1778,\"k1779\":1779,\"k1780\":1780,\"k1"
        "781\":1781,\"k1782\":1782,\"k1783\":1783,\"k1784\":1784,\"k1785"
        "\":1785,\"k1786\":1786,\"k1787\":1787,\"k1788\":1788,\"k1789\":1"
        "789,\"k1790\":1790,\"k1791\":1791,\"k1792\":1792,\"k1793\":1793,"
        "\"k1794\":1794,\"k1795\":1795,\"k1796\":1796,\"k1797\":1797,\"k1"
        "798\":1798,\"k1799\":1799,\"k1800\":1800,\"k1801\":1801,\"k1802"
        "\":1802,\"k1803\":1803,\"k1804\":1804,\"k1805\":1805,\"k1806\":1"
        "806,\"k1807\":1807,\"k1808\":1808,\"k1809\":1809,\"k1810\":1810,"
        "\"k1811\":1811,\"k1812\":1812,\"k1813\":1813,\"k1814\":1814,\"k1"
        "815\":1815,\"k1816\":1816,\"k1817\":1817,\"k1818\":1818,\"k1819"
        "\":1819,\"k1820\":1820,\"k1821\":1821,\"k1822\":1822,\"k1823\":1"
        "823,\"k1824\":1824,\"k1825\":1825,\"k1826\":1826,\"k1827\":1827,"
        "\"k1828\":1828,\"k1829\":1829,\"k1830\":1830,\"k1831\":1831,\"k1"
        "832\":1832,\"k1833\":1833,\"k1834\":1834,\"k1835\":1835,\"k1836"
        "\":1836,\"k1837\":1837,\"k1838\":1838,\"k1839\":1839,\"k1840\":1"
        "840,\"k1841\":1841,\"k1842\":1842,\"k1843\":1843,\"k1844\":1844,"
        "\"k1845\":1845,\"k1846\":1846,\"k1847\":1847,\"k1848\":1848,\"k1"
        "849\":1849,\"k1850\":1850,\"k1851\":1851,\"k1852\":1852,\"k1853"
        "\":1853,\"k1854\":1854,\"k1855\":1855,\"k1856\":1856,\"k1857\":1"
        "857,\"k1858\":1858,\"k1859\":1859,\"k1860\":1860,\"k1861\":1861,"
        "\"k1862\":1862,\"k1863\":1863,\"k1864\":1864,\"k1865\":1865,\"k1"
        "866\":1866,\"k1867\":1867,\"k1868\":1868,\"k1869\":1869,\"k1870"
        "\":1870,\"k1871\":1871,\"k1872\":1872,\"k1873\":1873,\"k1874\":1"
        "874,\"k1875\":1875,\"k1876\":1876,\"k1877\":1877,\"k1878\":1878,"
        "\"k1879\":1879,\"k1880\":1880,\"k1881\":1881,\"k1882\":1882,\"k1"
        "883\":1883,\"k1884\":1884,\"k1885\":1885,\"k1886\":1886,\"k1887"
        "\":1887,\"k1888\":1888,\"k1889\":1889,\"k1890\":1890,\"k1891\":1"
        "891,\"k1892\":1892,\"k1893\":1893,\"k1894\":1894,\"k1895\":1895,"
        "\"k1896\":1896,\"k1897\":1897,\"k1898\":1898,\"k1899\":1899,\"k1"
        "900\":1900,\"k1901\":1901,\"k1902\":1902,\"k1903\":1903,\"k1904"
        "\":1904,\"k1905\":1905,\"k1906\":1906,\"k1907\":1907,\"k1908\":1"
        "908,\"k1909\":1909,\"k1910\":1910,\"k1911\":1911,\"k1912\":1912,"
        "\"k1913\":1913,\"k1914\":1914,\"k1915\":1915,\"k1916\":1916,\"k1"
        "917\":1917,\"k1918\":1918,\"k1919\":1919,\"k1920\":1920,\"k1921"
        "\":1921,\"k1922\":1922,\"k1923\":1923,\"k1924\":1924,\"k1925\":1"
        "925,\"k1926\":1926,\"k1927\":1927,\"k1928\":1928,\"k1929\":1929,"
        "\"k1930\":1930,\"k1931\":1931,\"k1932\":1932,\"k1933\":1933,\"k1"
        "934\":1934,\"k1935\":1935,\"k1936\":1936,\"k1937\":1937,\"k1938"
        "\":1938,\"k1939\":1939,\"k1940\":1940,\"k1941\":1941,\"k1942\":1"
        "942,\"k1943\":1943,\"k1944\":1944,\"k1945\":1945,\"k1946\":1946,"
        "\"k1947\":1947,\"k1948\":1948,\"k1949\":1949,\"k1950\":1950,\"k1"
        "951\":1951,\"k1952\":1952,\"k1953\":1953,\"k1954\":1954,\"k1955"
        "\":1955,\"k1956\":1956,\"k1957\":1957,\"k1958\":1958,\"k1959\":1"
        "959,\"k1960\":1960,\"k1961\":1961,\"k1962\":1962,\"k1963\":1963,"
        "\"k1964\":1964,\"k1965\":1965,\"k1966\":1966,\"k1967\":1967,\"k1"
        "968\":1968,\"k1969\":1969,\"k1970\":1970,\"k1971\":1971,\"k1972"
        "\":1972,\"k1973\":1973,\"k1974\":1974,\"k1975\":1975,\"k1976\":1"
        "976,\"k1977\":1977,\"k1978\":1978,\"k1979\":1979,\"k1980\":1980,"
        "\"k1981\":1981,\"k1982\":1982,\"k1983\":1983,\"k1984\":1984,\"k1"
        "985\":1985,\"k1986\":1986,\"k1987\":1987,\"k1988\":1988,\"k1989"
        "\":1989,\"k1990\":1990,\"k1991\":1991,\"k1992\":1992,\"k1993\":1"
        "993,\"k1994\":1994,\"k1995\":1995,\"k1996\":1996,\"k1997\":1997,"
        "\"k1998\":1998,\"k1999\":1999}", NULL},

    /* ov_json_pointer_test.c */
    {"ov_json_pointer:parser_decode", 90,
     "{\"foo\":[\"bar\",\"baz\"],\"\":0,\"a/b\":1,\"c%d\":2,\"e^f\":3,"
     "\"g|h\":4,\"i\\\\j\":5,\"k\\\"l\":6,\" \":7,\"m~n\":8}",
     true, "{\"\":0,\" \":7,\"a/b\":1,\"c%d\":2,\"e^f\":3,\"foo\":[\"bar\","
        "\"baz\"],\"g|h\":4,\"i\\\\j\":5,\"k\\\"l\":6,\"m~n\":8}", NULL},
    {"ov_json_pointer:parser_decode", 24,
     "{\"a\":{\"\":{\"b\":1},\"b\":2}}",
     true, "{\"a\":{\"\":{\"b\":1},\"b\":2}}", NULL},

    /* ov_json_string_test.c */
    {"ov_json_string:parser_decode", 6,
     "\"a\\\"b\"",
     true, "\"a\\\"b\"", NULL},
    {"ov_json_string:parser_decode", 6,
     "\"a\\\\b\"",
     true, "\"a\\\\b\"", NULL},
    {"ov_json_string:parser_decode", 5,
     "\"a/b\"",
     true, "\"a/b\"", NULL},
    {"ov_json_string:parser_decode", 19,
     "\"line\\r\\nnext\\ttab\"",
     true, "\"line\\r\\nnext\\ttab\"", NULL},
    {"ov_json_string:parser_decode", 6,
     "\"\\b\\f\"",
     true, "\"\\b\\f\"", NULL},
    {"ov_json_string:parser_decode", 14,
     "\"\\u0001\\u001f\"",
     true, "\"\\u0001\\u001f\"", NULL},
    {"ov_json_string:parser_decode", 3,
     "\"\177\"",
     true, "\"\177\"", NULL},
    {"ov_json_string:parser_decode", 7,
     "\"\303\244\342\202\254\"",
     true, "\"\303\244\342\202\254\"", NULL},
    {"ov_json_string:parser_decode", 35,
     "\"v=0\\r\\no=- 0 0 IN IP4 0.0.0.0\\r\\n\"",
     true, "\"v=0\\r\\no=- 0 0 IN IP4 0.0.0.0\\r\\n\"", NULL},
    {"ov_json_string:parser_decode", 6,
     "\"\\\\\\\"\"",
     true, "\"\\\\\\\"\"", NULL},
    {"ov_json_string:unescape", 4,
     "a\\/b",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u0041",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u00e4",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u00E4",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u20ac",
     false, NULL, NULL},
    {"ov_json_string:unescape", 12,
     "\\ud834\\udd1e",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u000a",
     false, NULL, NULL},
    {"ov_json_string:unescape", 8,
     "x\\u0022y",
     false, NULL, NULL},
    {"ov_json_string:unescape", 1,
     "\\",
     false, NULL, NULL},
    {"ov_json_string:unescape", 2,
     "a\\",
     false, NULL, NULL},
    {"ov_json_string:unescape", 2,
     "\\x",
     false, NULL, NULL},
    {"ov_json_string:unescape", 2,
     "\\u",
     false, NULL, NULL},
    {"ov_json_string:unescape", 4,
     "\\u12",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u12G4",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u 123",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\ud834",
     false, NULL, NULL},
    {"ov_json_string:unescape", 7,
     "\\ud834x",
     false, NULL, NULL},
    {"ov_json_string:unescape", 12,
     "\\ud834\\u0041",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\udd1e",
     false, NULL, NULL},
    {"ov_json_string:unescape", 6,
     "\\u0000",
     false, NULL, NULL},
    {"ov_json_string:unescape", 3,
     "a\"b",
     false, NULL, NULL},
    {"ov_json_string:unescape", 3,
     "a\nb",
     false, NULL, NULL},
    {"ov_json_string:unescape", 1,
     "\037",
     false, NULL, NULL},
    {"ov_json_string:unescape", 2,
     "ab",
     false, NULL, NULL},

    /* ov_json_test.c */
    {"ov_json:parser_decode", 2,
     "1 ",
     true, "1", NULL},
    {"ov_json:parser_decode", 12,
     "{ not json }",
     false, NULL, NULL},
    {"ov_json:parser_decode", 75,
     "{\"1\":\"1\",\"2\":2,\"3\":true,\"4\":false,\"5\":null,\"6\":[1]"
     ",\"7\":{},\"emptyarray\":[]}\n",
     true, "{\"1\":\"1\",\"2\":2,\"3\":true,\"4\":false,\"5\":null,\"6\":[1]"
        ",\"7\":{},\"emptyarray\":[]}", NULL},
    {"ov_json:parser_decode", 12,
     "{\"a\":[1,2]}\n",
     true, "{\"a\":[1,2]}", NULL},
    {"ov_json:parser_decode", 5,
     "{\"a\":",
     false, NULL, NULL},
    {"ov_json:parser_decode", 9,
     "{}garbage",
     false, NULL, NULL},
    {"ov_json:parser_decode", 7,
     "trueXYZ",
     false, NULL, NULL},
    {"ov_json:parser_decode", 7,
     "[1,2] 3",
     false, NULL, NULL},
    {"ov_json:parser_decode", 6,
     "123abc",
     false, NULL, NULL},
    {"ov_json:parser_decode", 11,
     "{\"a\":1} \r\n\t",
     true, "{\"a\":1}", NULL},

    /* ov_json_value_test.c */
    {"ov_json_value:parser_decode", 34,
     "{\"1\":1,\"two\":[true,1,{\"x\":false}]}",
     true, "{\"1\":1,\"two\":[true,1,{\"x\":false}]}", NULL},
    {"ov_json_value:parser_decode", 18,
     "\"echo_cancellator\"",
     true, "\"echo_cancellator\"", NULL},
    {"ov_json_value:parser_decode", 30,
     "{\"type\": \"\"echo_cancellator\"\"}",
     false, NULL, NULL},
    {"ov_json_value:parser_decode", 31,
     "{\"type\":\"\\\"echo_cancellator\\\"\"}",
     true, "{\"type\":\"\\\"echo_cancellator\\\"\"}", NULL},
    {"ov_json_value:parser_decode", 34,
     "{\n\t\"type\":\"\\\"echo_cancellator\\\"\"\n}",
     true, "{\"type\":\"\\\"echo_cancellator\\\"\"}", NULL},

    /* ov_registered_cache_json_test.c */
    {"ov_registered_cache_json:parser_decode", 18,
     "{\"enabled\": false}",
     true, "{\"enabled\":false}", NULL},
    {"ov_registered_cache_json:parser_decode", 58,
     "{\"enabled\": true,\"sizes\": {\"draupnir\":1,\"gullinborsti\":3"
     "}}",
     true, "{\"enabled\":true,\"sizes\":{\"draupnir\":1,\"gullinborsti\":3}}", NULL},
};

/*----------------------------------------------------------------------------*/

static bool check_case(size_t index, const json_case *c) {

    bool ok = false;
    ov_value *value = NULL;
    ov_value *expect = NULL;
    ov_value *again = NULL;
    char *encoded = NULL;

    /* An exact copy without a terminating 0, so reads past the input are
     * found by the address sanitizer */
    char *input = malloc(c->length);
    if (!input)
        goto done;
    memcpy(input, c->input, c->length);

    ov_value_error err = {0};
    value = ov_value_json_parse(input, c->length, ov_value_config_default(),
                                &err);

    if (!c->valid) {
        ok = (NULL == value) && (OV_VALUE_OK != err.code);
        goto done;
    }

    if (!value)
        goto done;

    expect = ov_value_json_decode(c->expect);
    if (!expect || !ov_value_equals(value, expect))
        goto done;

    encoded = ov_value_json_encode(value);
    if (!encoded)
        goto done;

    again = ov_value_json_parse(encoded, strlen(encoded),
                                ov_value_config_default(), NULL);
    ok = again && ov_value_equals(value, again);

done:
    if (!ok) {
        fprintf(stderr,
                "case %zu (%s, %zu bytes) expected %s, ov_value %s: %s\n",
                index, c->origin, c->length, c->valid ? "valid" : "invalid",
                value ? "accepted" : "refused", value ? "" : err.message);
    }

    free(input);
    free(encoded);
    ov_value_free(value);
    ov_value_free(expect);
    ov_value_free(again);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_ov_json_inputs(void) {

    size_t count = sizeof(ov_json_cases) / sizeof(ov_json_cases[0]);
    size_t failed = 0;

    for (size_t i = 0; i < count; i++) {
        if (!check_case(i, &ov_json_cases[i]))
            failed++;
    }

    testrun(0 == failed);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_json_deviations(void) {

    /* The inputs ov_json and ov_value handle differently, explicitly */

    size_t count = sizeof(ov_json_cases) / sizeof(ov_json_cases[0]);
    size_t deviations = 0;

    for (size_t i = 0; i < count; i++) {
        if (ov_json_cases[i].note) {
            testrun(!ov_json_cases[i].valid);
            deviations++;
        }
    }

    testrun(5 == deviations);

    /* A trailing NUL is not whitespace (RFC 8259 2) */
    testrun(!ov_value_json_parse("{}\0", 3, ov_value_config_default(), NULL));
    ov_value *v = ov_value_json_parse("{}\0", 2, ov_value_config_default(), NULL);
    testrun(v);
    v = ov_value_free(v);

    /* Underflow rounds to 0 (or a subnormal), keeping the sign, as in
     * ov_json and JavaScript; overflow is refused */
    v = ov_value_json_decode("1e-400");
    testrun(v);
    testrun(0.0 == ov_value_get_number(v));
    v = ov_value_free(v);

    v = ov_value_json_decode("-1e-400");
    testrun(v);
    testrun(0.0 == ov_value_get_number(v));
    testrun(signbit(ov_value_get_number(v)));
    v = ov_value_free(v);

    v = ov_value_json_decode("4.9e-324");
    testrun(v);
    testrun(0.0 < ov_value_get_number(v));
    v = ov_value_free(v);

    testrun(!ov_value_json_decode("[1e400]"));
    testrun(!ov_value_json_decode("-1e400"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *nested(const char *open, const char *close, size_t depth) {

    size_t lo = strlen(open);
    size_t lc = strlen(close);
    char *buf = calloc(1, depth * (lo + lc) + 2);
    if (!buf)
        return NULL;

    char *p = buf;
    for (size_t i = 0; i < depth; i++, p += lo)
        memcpy(p, open, lo);
    *p++ = '0';
    for (size_t i = 0; i < depth; i++, p += lc)
        memcpy(p, close, lc);
    return buf;
}

/*----------------------------------------------------------------------------*/

int test_ov_json_nesting_bombs(void) {

    /* The deep nesting inputs of ov_json_grammar_test.c, 200 to 600 KB,
     * generated instead of stored: both codecs refuse them */
    struct {
        const char *open;
        const char *close;
        size_t depth;
    } bombs[] = {
        {"[", "]", 100000},
        {"{\"a\":", "}", 100000},
        {"[{\"a\":", "}]", 50000},
    };

    for (size_t i = 0; i < sizeof(bombs) / sizeof(bombs[0]); i++) {

        char *in = nested(bombs[i].open, bombs[i].close, bombs[i].depth);
        testrun(in);

        ov_value_error err = {0};
        testrun(NULL == ov_value_json_parse(in, strlen(in),
                                            ov_value_config_default(), &err));
        testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
        free(in);
    }

    /* Within the default depth both nest fine */
    char *in = nested("[", "]", 100);
    testrun(in);
    ov_value *v = ov_value_json_decode(in);
    testrun(v);
    v = ov_value_free(v);
    free(in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *input;
    size_t length; // 0: strlen(input)

    // limits, 0 is the default
    size_t max_string_length;
    size_t max_nodes;
    size_t max_depth;
    size_t max_input_size;

    ov_value_error_code code;

    // content of the string parsed, if code is OV_VALUE_OK
    const char *string;

} limit_case;

/*----------------------------------------------------------------------------*/

int test_json_string_limits_and_errors(void) {

    const limit_case cases[] = {

        /* length of a string without escapes */
        {.input = "\"abcd\"", .max_string_length = 4, .string = "abcd"},
        {.input = "\"abcde\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},

        /* ... with escapes, counted as the bytes of the result */
        {.input = "\"abc\\n\"", .max_string_length = 4, .string = "abc\n"},
        {.input = "\"\\na\\tb\"", .max_string_length = 4, .string = "\na\tb"},
        {.input = "\"\\\"\\\\\\/\\b\"",
         .max_string_length = 4,
         .string = "\"\\/\b"},
        {.input = "\"\\f\\r\"", .max_string_length = 2, .string = "\f\r"},
        {.input = "\"abcde\\n\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"abcd\\n\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"a\\nbcdef\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"abc\\nde\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"\\n\\n\\n\\n\\n\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"ab\\u00e9\"",
         .max_string_length = 4,
         .string = "ab\xc3\xa9"},
        {.input = "\"abc\\u00e9\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"\\ud83d\\ude00\"",
         .max_string_length = 4,
         .string = "\xf0\x9f\x98\x80"},
        {.input = "\"a\\ud83d\\ude00\"",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "\"\\u20ac\"", .max_string_length = 3, .string = "\xe2\x82\xac"},
        {.input = "\"\\u20ac\"",
         .max_string_length = 2,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},

        // the key of an object is a string
        {.input = "{\"abcde\":1}",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "{\"ab\\ncde\":1}",
         .max_string_length = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},

        /* escapes */
        {.input = "\"\\u0000\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"a\\u0000b\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\udc00\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\udfff\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800x\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\\n\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\\u0041\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\\ud800\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\\ue000\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\\u", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800\\", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\ud800", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"a\\x\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"a\\U0041\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"a\\'\"", .code = OV_VALUE_ERR_INVALID_ESCAPE},
        {.input = "\"\\udbff\\udfff\"", .string = "\xf4\x8f\xbf\xbf"},
        {.input = "\"\\ud7ff\\ue000\"", .string = "\xed\x9f\xbf\xee\x80\x80"},
        {.input = "\"\\u0001\\u007f\"", .string = "\x01\x7f"},

        /* end of the input within a string */
        {.input = "\"", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "\"abc", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "\"abc\\", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "\"abc\\n", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "\"abc\\ndef", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "\"abc\\\"", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "{\"abc", .code = OV_VALUE_ERR_UNEXPECTED_EOF},

        /* control characters */
        {.input = "\"a\x01\"", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "\"a\nb\"", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "\"a\\n\x01\"", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "\"a\\nb\tc\"", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "\"a\\n\x1f", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "\"a\x7f\"", .string = "a\x7f"},

        /* no string where one is expected */
        {.input = "{1:2}", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "{null:2}", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "{\"a\":1,}", .code = OV_VALUE_ERR_SYNTAX},

        /* input */
        {.input = "\"abc\" x", .code = OV_VALUE_ERR_SYNTAX},
        {.input = "\"abc\"\"abc\"", .code = OV_VALUE_ERR_SYNTAX},
        {.input = " \t\r\n\"abc\" \t\r\n", .string = "abc"},
        {.input = "\xef\xbb\xbf\"abc\"", .string = "abc"},
        {.input = "\xef\xbb\xbf", .code = OV_VALUE_ERR_UNEXPECTED_EOF},
        {.input = "\xef\xbb\"abc\"", .code = OV_VALUE_ERR_UTF8},
        {.input = "\"a\xff\"", .code = OV_VALUE_ERR_UTF8},
        {.input = "\"a\xc3\"", .code = OV_VALUE_ERR_UTF8},
        {.input = "\"a\xed\xa0\x80\"", .code = OV_VALUE_ERR_UTF8},
        {.input = "\"abc\"", .max_input_size = 5, .string = "abc"},
        {.input = "\"abc\" ",
         .max_input_size = 5,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},

        /* nodes and depth */
        {.input = "\"abc\"", .max_nodes = 1, .max_depth = 1, .string = "abc"},
        {.input = "[1,2,3,4,5,6,7,8]",
         .max_nodes = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "{\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5}",
         .max_nodes = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "[\"a\",\"b\",\"c\",\"d\",\"e\"]",
         .max_nodes = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "[true,false,null,true,false]",
         .max_nodes = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "[[],[],[],[],[]]",
         .max_nodes = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "[{},{},{},{},{}]",
         .max_nodes = 4,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "[[[[[[1]]]]]]",
         .max_depth = 3,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
        {.input = "{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":1}}}}}",
         .max_depth = 3,
         .code = OV_VALUE_ERR_LIMIT_EXCEEDED},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        const limit_case *c = &cases[i];
        size_t length = c->length ? c->length : strlen(c->input);

        ov_value_config config = ov_value_config_default();

        if (c->max_string_length)
            config.limits.max_string_length = c->max_string_length;
        if (c->max_nodes)
            config.limits.max_nodes = c->max_nodes;
        if (c->max_depth)
            config.limits.max_depth = c->max_depth;
        if (c->max_input_size)
            config.limits.max_input_size = c->max_input_size;

        // exact size, nothing to read behind the input
        char *input = malloc(length);
        testrun(input);
        memcpy(input, c->input, length);

        ov_value_error err = {0};
        memset(&err, 0xff, sizeof(err));

        ov_value *value = ov_value_json_parse(input, length, config, &err);

        bool ok = (c->code == err.code);

        if (OV_VALUE_OK == c->code) {

            ok = ok && ov_value_is_string(value) &&
                 (strlen(c->string) == ov_value_get_string_len(value)) &&
                 (0 == strcmp(c->string, ov_value_get_string(value)));

        } else {

            ok = ok && (NULL == value) && (0 != err.message[0]) &&
                 (err.offset <= length) && (err.line >= 1) && (err.column >= 1);
        }

        if (!ok)
            fprintf(stderr, "case %zu |%s| code %i (%s), expected %i\n", i,
                    c->input, (int)err.code, value ? "accepted" : err.message,
                    (int)c->code);

        testrun(ok);

        // the same result without an error to set
        ov_value *again = ov_value_json_parse(input, length, config, NULL);
        testrun((NULL == value) == (NULL == again));
        if (value)
            testrun(ov_value_equals(value, again));

        again = ov_value_free(again);
        value = ov_value_free(value);
        free(input);
    }

    /* position of an error */

    ov_value_error err = {0};
    const char *lines = "[\n1,\n \"a\\x\"]";
    testrun(NULL == ov_value_json_parse(lines, strlen(lines),
                                        ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_INVALID_ESCAPE == err.code);
    testrun(3 == err.line);

    const char *utf8 = "[1,\n\"a\xff\"]";
    testrun(NULL == ov_value_json_parse(utf8, strlen(utf8),
                                        ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_UTF8 == err.code);
    testrun(6 == err.offset);
    testrun(2 == err.line);
    testrun(3 == err.column);

    /* (a byte order mark is no column) */
    testrun(NULL == ov_value_json_parse("\xEF\xBB\xBF[x]", 6,
                                        ov_value_config_default(), &err));
    testrun(1 == err.line);
    testrun(2 == err.column);

    /* no input */

    memset(&err, 0xff, sizeof(err));
    testrun(NULL ==
            ov_value_json_parse(NULL, 5, ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
    testrun((1 == err.line) && (1 == err.column) && (0 == err.offset));

    memset(&err, 0xff, sizeof(err));
    testrun(NULL ==
            ov_value_json_parse("1", 0, ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);

    testrun(NULL == ov_value_json_parse(NULL, 5, ov_value_config_default(), NULL));
    testrun(NULL == ov_value_json_parse("1", 0, ov_value_config_default(), NULL));
    testrun(NULL == ov_value_json_decode(NULL));
    testrun(NULL == ov_value_json_decode(""));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_json_number_limits(void) {

    struct {
        const char *input;
        bool valid;
        bool is_int;
        int64_t integer;
        double number;
    } cases[] = {
        {"0", true, true, 0, 0},
        {"-0", true, true, 0, 0},
        {"9223372036854775807", true, true, INT64_MAX, 0},
        {"-9223372036854775807", true, true, -INT64_MAX, 0},
        {"-9223372036854775808", true, true, INT64_MIN, 0},
        // no integer of 64 bit any more
        {"9223372036854775808", true, false, 0, 9223372036854775808.0},
        {"-9223372036854775809", true, false, 0, -9223372036854775808.0},
        {"18446744073709551616", true, false, 0, 18446744073709551616.0},
        {"100000000000000000000000000000", true, false, 0, 1e29},
        {"0.5", true, false, 0, 0.5},
        {"-0.5", true, false, 0, -0.5},
        {"0e0", true, false, 0, 0},
        {"1E2", true, false, 0, 100},
        {"1e+2", true, false, 0, 100},
        {"25e-2", true, false, 0, 0.25},
        {"1.5e3", true, false, 0, 1500},
        {"1e308", true, false, 0, 1e308},
        // underflow is 0
        {"1e-400", true, false, 0, 0},
        {"-1e-400", true, false, 0, 0},
        // overflow is refused
        {"1e309", false, false, 0, 0},
        {"-1e309", false, false, 0, 0},
        {"1e400", false, false, 0, 0},
        // no numbers
        {"-", false, false, 0, 0},
        {"+1", false, false, 0, 0},
        {"-a", false, false, 0, 0},
        {"01", false, false, 0, 0},
        {"-01", false, false, 0, 0},
        {"00", false, false, 0, 0},
        {"1.", false, false, 0, 0},
        {"1.e2", false, false, 0, 0},
        {".5", false, false, 0, 0},
        {"1.a", false, false, 0, 0},
        {"1e", false, false, 0, 0},
        {"1e+", false, false, 0, 0},
        {"1e-", false, false, 0, 0},
        {"1ex", false, false, 0, 0},
        {"1e+x", false, false, 0, 0},
        {"1e2.5", false, false, 0, 0},
        {"0x10", false, false, 0, 0},
        {"1 2", false, false, 0, 0},
        {"--1", false, false, 0, 0},
        {"Infinity", false, false, 0, 0},
        {"NaN", false, false, 0, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_value_error err = {0};

        ov_value *value =
            ov_value_json_parse(cases[i].input, strlen(cases[i].input),
                                ov_value_config_default(), &err);

        bool ok = false;

        if (!cases[i].valid) {

            ok = (NULL == value) && (OV_VALUE_ERR_SYNTAX == err.code);

        } else if (cases[i].is_int) {

            ok = ov_value_is_int(value) &&
                 (cases[i].integer == ov_value_get_int(value));

        } else {

            ok = ov_value_is_double(value) &&
                 (cases[i].number == ov_value_get_double(value));
        }

        if (!ok)
            fprintf(stderr, "number case %zu |%s| %s\n", i, cases[i].input,
                    value ? "accepted" : err.message);

        testrun(ok);

        // ... the same as item of a list
        char list[128] = {0};
        snprintf(list, sizeof(list), "[%s]", cases[i].input);
        ov_value *array = ov_value_json_decode(list);
        testrun(cases[i].valid == (NULL != array));
        if (array)
            testrun(ov_value_equals(value, ov_value_array_get(array, 0)));

        array = ov_value_free(array);
        value = ov_value_free(value);
    }

    /* Numbers longer than the buffer on the stack (128 bytes). */

    char digits[512] = {0};

    // 1 with 199 zeros behind the point: a double
    memset(digits, '0', 202);
    digits[0] = '1';
    digits[1] = '.';
    ov_value *value = ov_value_json_decode(digits);
    testrun(ov_value_is_double(value));
    testrun(1.0 == ov_value_get_double(value));
    value = ov_value_free(value);

    // 200 digits of an integer: 1e199
    memset(digits, 0, sizeof(digits));
    memset(digits, '0', 200);
    digits[0] = '1';
    value = ov_value_json_decode(digits);
    testrun(ov_value_is_double(value));
    testrun(1e199 == ov_value_get_double(value));
    value = ov_value_free(value);

    // 127 and 128 bytes
    memset(digits, 0, sizeof(digits));
    memset(digits, '0', 127);
    digits[0] = '2';
    value = ov_value_json_decode(digits);
    testrun(ov_value_is_double(value));
    testrun(2e126 == ov_value_get_double(value));
    value = ov_value_free(value);

    digits[127] = '0';
    value = ov_value_json_decode(digits);
    testrun(ov_value_is_double(value));
    testrun(2e127 == ov_value_get_double(value));
    value = ov_value_free(value);

    // 400 digits are no double
    memset(digits, 0, sizeof(digits));
    memset(digits, '9', 400);
    ov_value_error err = {0};
    testrun(NULL == ov_value_json_parse(digits, 400, ov_value_config_default(),
                                        &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    // ... but behind the point they are
    digits[1] = '.';
    value = ov_value_json_decode(digits);
    testrun(ov_value_is_double(value));
    testrun(10.0 == ov_value_get_double(value));
    value = ov_value_free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Bytes which are no UTF-8 are written as U+FFFD: what is encoded can be
 * decoded */
int test_json_duplicate_keys(void) {

    /* Below and above the number of keys from which on an object has an
     * index, with a duplicate of each key, also one with escapes */

    ov_value_config keep = ov_value_config_default();
    keep.options.reject_duplicate_keys = false;

    for (int count = 1; count <= 40; count++) {

        for (int twice = 0; twice < count; twice++) {

            char json[1024] = "{";
            size_t used = 1;

            for (int i = 0; i < count; i++)
                used += (size_t)snprintf(json + used, sizeof(json) - used,
                                         "\"k%02d\":[%d],", i, i);

            char *last = json + used - 1;
            *last = '}';

            ov_value *v = ov_value_json_decode(json);
            testrun(v);
            testrun((size_t)count == ov_value_object_count(v));
            v = ov_value_free(v);

            /* k is \u006b */
            snprintf(last, sizeof(json) - used, ",\"%s%02d\":{\"a\":[1]}}",
                     (twice % 2) ? "\\u006b" : "k", twice);

            ov_value_error err = {0};
            testrun(!ov_value_json_parse(json, strlen(json),
                                         ov_value_config_default(), &err));
            testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);
            testrun(strlen(json) - 1 == err.offset);

            /* the last one is taken */
            v = ov_value_json_parse(json, strlen(json), keep, &err);
            testrun(v);
            testrun((size_t)count == ov_value_object_count(v));

            char key[8];
            snprintf(key, sizeof(key), "k%02d", twice);
            testrun(ov_value_is_object(ov_value_object_get(v, key)));
            v = ov_value_free(v);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_json_encode_invalid_utf8(void) {

    struct {
        const char *in;
        const char *out;
    } cases[] = {
        {"M\xfcller", "\"M\xef\xbf\xbdller\""},
        {"\xff", "\"\xef\xbf\xbd\""},
        {"a\"\xe2\x82", "\"a\\\"\xef\xbf\xbd\xef\xbf\xbd\""},
        {"M\xc3\xbcller \xe2\x82\xac", "\"M\xc3\xbcller \xe2\x82\xac\""},
        {"", "\"\""},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_value *value = ov_value_string(cases[i].in);
        testrun(value);
        char *string = ov_value_json_encode(value);
        testrun(string);
        testrun(0 == strcmp(string, cases[i].out));

        ov_value *back = ov_value_json_decode(string);
        testrun(back);
        free(string);
        ov_value_free(back);
        ov_value_free(value);
    }

    ov_value *object = ov_value_object();
    testrun(ov_value_object_set(object, "k\xfc", ov_value_null()));
    char *string = ov_value_json_encode(object);
    testrun(string);
    testrun(0 == strcmp(string, "{\"k\xef\xbf\xbd\":null}"));
    free(string);

    // two keys which are the same one once they are written
    testrun(ov_value_object_set(object, "k\xef\xbf\xbd", ov_value_null()));
    testrun(NULL == ov_value_json_encode(object));
    testrun(ov_value_object_del(object, "k\xfc"));
    testrun(ov_value_object_set(object, "x\xfc", ov_value_null()));
    testrun(ov_value_object_set(object, "x\xfd", ov_value_null()));
    testrun(NULL == ov_value_json_encode(object));
    ov_value_free(object);

    // many of them are no reason to compare each one with each other
    object = ov_value_object();
    for (int i = 0; i < 20000; i++) {
        char key[20] = {0};
        snprintf(key, sizeof(key), "%i\xfc", i);
        testrun(ov_value_object_set(object, key, ov_value_null()));
    }
    const clock_t start = clock();
    string = ov_value_json_encode(object);
    testrun(string);
    testrun(5 * CLOCKS_PER_SEC > clock() - start);
    free(string);
    ov_value_free(object);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_json_encode_and_files(void) {

    ov_value *value = ov_value_json_decode("[1,{\"a\":[]}]");
    testrun(value);

    /* indentation of 2 by default and 16 at most */

    char *string = ov_value_json_encode_pretty(value, 0);
    testrun(string);
    char *two = ov_value_json_encode_pretty(value, 2);
    testrun(two);
    testrun(0 == strcmp(string, two));
    testrun(strstr(string, "[\n  1,\n  {\n    \"a\""));
    free(string);
    free(two);

    string = ov_value_json_encode_pretty(value, 100);
    testrun(string);
    char *sixteen = ov_value_json_encode_pretty(value, 16);
    testrun(sixteen);
    testrun(0 == strcmp(string, sixteen));
    testrun(strstr(string, "[\n                1,\n                {\n"));
    free(string);
    free(sixteen);

    string = ov_value_json_encode_pretty(value, 1);
    testrun(string);
    testrun(strstr(string, "[\n 1,\n {\n  \"a\""));

    // pretty or not, the same content
    ov_value *again = ov_value_json_decode(string);
    testrun(ov_value_equals(value, again));
    again = ov_value_free(again);
    free(string);

    string = ov_value_json_encode(value);
    testrun(string);
    testrun(0 == strcmp(string, "[1,{\"a\":[]}]"));
    free(string);

    testrun(NULL == ov_value_json_encode(NULL));
    testrun(NULL == ov_value_json_encode_pretty(NULL, 2));

    char junk[64] = {0};
    testrun(NULL == ov_value_json_encode((ov_value *)junk));

    /* escapes of a string written */

    ov_value *text = ov_value_string("\"\\/\b\f\n\r\t\x01\x1f\x7f\xc3\xa9");
    testrun(text);
    string = ov_value_json_encode(text);
    testrun(string);
    again = ov_value_json_decode(string);
    testrun(ov_value_equals(text, again));
    testrun(strstr(string, "\\\""));
    testrun(strstr(string, "\\\\"));
    testrun(strstr(string, "\\b\\f\\n\\r\\t"));
    testrun(strstr(string, "\\u0001"));
    testrun(strstr(string, "\\u001f") || strstr(string, "\\u001F"));
    testrun(strstr(string, "\xc3\xa9"));
    // no control character is written as it is
    for (char *c = string; *c; c++)
        testrun((unsigned char)*c >= 0x20);
    again = ov_value_free(again);
    text = ov_value_free(text);
    free(string);

    /* files */

    char path[] = "/tmp/ov_value_json_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    close(fd);

    testrun(!ov_value_json_write_file(NULL, value, false));
    testrun(!ov_value_json_write_file("", value, false));
    testrun(!ov_value_json_write_file(path, NULL, false));
    testrun(!ov_value_json_write_file(path, (ov_value *)junk, true));
    testrun(!ov_value_json_write_file("/nonexistent/dir/of/ov_value/x.json",
                                      value, false));

    ov_value_error err = {0};

    struct stat before = {0};
    struct stat after = {0};
    testrun(0 == stat(path, &before));

    testrun(ov_value_json_write_file(path, value, false));
    again = ov_value_json_read_file(path, ov_value_config_default(), &err);
    testrun(again);
    testrun(OV_VALUE_OK == err.code);
    testrun(ov_value_equals(value, again));
    again = ov_value_free(again);

    // replaced as a whole by another file, with the mode of the former one
    testrun(0 == stat(path, &after));
    testrun(before.st_ino != after.st_ino);
    testrun(0600 == (after.st_mode & 07777));

    testrun(ov_value_json_write_file(path, value, true));
    again = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(again);
    testrun(ov_value_equals(value, again));
    again = ov_value_free(again);

    // a file larger than the input allowed
    ov_value_config config = ov_value_config_default();
    config.limits.max_input_size = 4;
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_json_read_file(path, config, &err));
    testrun((OV_VALUE_ERR_IO == err.code) ||
            (OV_VALUE_ERR_LIMIT_EXCEEDED == err.code));
    testrun(NULL == ov_value_json_read_file(path, config, NULL));

    // a file which is no JSON
    FILE *file = fopen(path, "w");
    testrun(file);
    testrun(0 < fputs("[1,", file));
    fclose(file);

    memset(&err, 0xff, sizeof(err));
    testrun(NULL ==
            ov_value_json_read_file(path, ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_UNEXPECTED_EOF == err.code);

    testrun(0 == unlink(path));

    // no file
    memset(&err, 0xff, sizeof(err));
    testrun(NULL ==
            ov_value_json_read_file(path, ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_IO == err.code);
    testrun(0 != err.message[0]);
    testrun(NULL ==
            ov_value_json_read_file(path, ov_value_config_default(), NULL));

    memset(&err, 0xff, sizeof(err));
    testrun(NULL ==
            ov_value_json_read_file(NULL, ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_json_read_file("", ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
    testrun(NULL ==
            ov_value_json_read_file(NULL, ov_value_config_default(), NULL));
    testrun(NULL == ov_value_json_read_file("", ov_value_config_default(), NULL));

    value = ov_value_free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The buffers of the functions themselves are wiped before they are freed: raw
 * content of a file, JSON written to a file, strings and keys unescaped */
static int test_json_wiped(void) {

    char path[] = "/tmp/ov_value_json_wiped_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    close(fd);

    // it does see one
    char *block = strdup(SECRET);
    testrun(block);
    checked_free(block);
    testrun(1 == g_secrets_freed);
    g_secrets_freed = 0;

    ov_value *value = ov_value_json_decode(
        "{\"S3cretPassw0rd\":\"S3cretPassw0rd\","
        "\"S3cretPassw0rd\\n\":\"S3cretPassw0rd\\n\"}");
    testrun(value);
    testrun(0 == g_secrets_freed);

    testrun(ov_value_json_write_file(path, value, false));
    testrun(0 == g_secrets_freed);
    testrun(ov_value_json_write_file(path, value, true));
    testrun(0 == g_secrets_freed);

    ov_value *again =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(again);
    testrun(ov_value_equals(value, again));
    testrun(0 == g_secrets_freed);
    ov_value_free(again);
    ov_value_free(value);

    // each way out with a key which was unescaped, and a file which is no JSON
    static const char *const bad[] = {
        "{\"S3cretPassw0rd\\n\" 1}", "{\"S3cretPassw0rd\\n\":x}",
        "{\"S3cretPassw0rd\\n\":1,\"S3cretPassw0rd\\n\":2}"};

    ov_value_config config = ov_value_config_default();
    config.options.reject_duplicate_keys = true;

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(!ov_value_json_parse(bad[i], strlen(bad[i]), config, NULL));
        testrun(0 == g_secrets_freed);

        FILE *file = fopen(path, "w");
        testrun(file);
        testrun(0 <= fputs(bad[i], file));
        testrun(0 == fclose(file));
        testrun(!ov_value_json_read_file(path, config, NULL));
        testrun(0 == g_secrets_freed);
    }

    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_json_inputs);
    testrun_test(test_ov_json_deviations);
    testrun_test(test_ov_json_nesting_bombs);

    testrun_test(test_json_string_limits_and_errors);
    testrun_test(test_json_number_limits);
    testrun_test(test_json_duplicate_keys);
    testrun_test(test_json_encode_invalid_utf8);
    testrun_test(test_json_encode_and_files);
    testrun_test(test_json_wiped);

    return testrun_counter;
}

testrun_run(all_tests);
