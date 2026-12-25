/***

Copyright   2017        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec_factory_tests.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-06

     \ingroup            empty

     \brief              empty

 **/

#include "ov_codec_factory.c"

#include <ov_base/ov_utils.h>
#include <ov_test/ov_test.h>

#include <limits.h>
#include <sys/resource.h>

/******************************************************************************
 *                               Other helpers
 ******************************************************************************/

/*
 * This functio nis here only to have a neat way for inspecting
 * factories in gdb...
 */
char *factory_to_string(const ov_codec_factory *factory) {

    if (0 == factory) {

        return strdup("NULL");
    }

    char s1[4096] = {0};

    const size_t BUFSIZE = sizeof(s1);

    snprintf(s1, BUFSIZE, "{ ");

    codec_entry *e = (codec_entry *)factory;

    while (e->next) {

        strncat(s1, " ", BUFSIZE);
        strncat(s1, e->next->codec_name, BUFSIZE);

        e = e->next;
    }

    strncat(s1, "}", BUFSIZE);
    s1[sizeof(s1) - 1] = 0;

    return strdup(s1);
}

/*****************************************************************************
                                  Codec Mockup
 ****************************************************************************/

#define MOCKUP_MAGIC_NUMBER 0x12faaf21

/*----------------------------------------------------------------------------*/

struct mockup_codec {

    ov_codec public;

    ov_value *parameters;
};

/*----------------------------------------------------------------------------*/

static const char *mockup_type_id(const ov_codec *codec) { UNUSED(codec); return "mockup_1"; }

/*----------------------------------------------------------------------------*/

static ov_codec *mockup_free(ov_codec *codec) {

    if (0 == codec) {
        return codec;
    }

    struct mockup_codec *mc = (struct mockup_codec *)codec;

    mc->parameters = ov_value_free(mc->parameters);
    TEST_ASSERT(0 == mc->parameters);

    free(codec);

    return 0;
}

/*----------------------------------------------------------------------------*/

static int32_t mockup_encode(ov_codec *codec, const uint8_t *input,
                             size_t length, uint8_t *output,
                             size_t max_out_length) {

    TEST_ASSERT(0 != codec);
    TEST_ASSERT(0 != input);
    TEST_ASSERT(0 != output);

    size_t l = (length > max_out_length) ? max_out_length : length;

    memcpy(output, input, l);

    return l / sizeof(int16_t);
}

/*----------------------------------------------------------------------------*/

static int32_t mockup_decode(ov_codec *codec, uint64_t seq_number,
                             const uint8_t *input, size_t length,
                             uint8_t *output, size_t max_out_length) {

    UNUSED(seq_number);

    TEST_ASSERT(0 != codec);
    TEST_ASSERT(0 != input);
    TEST_ASSERT(0 != output);

    size_t l = (length > max_out_length) ? max_out_length : length;

    memcpy(output, input, l);

    return l / sizeof(int16_t);
}

/*----------------------------------------------------------------------------*/

static ov_value *mockup_parameters(const ov_codec *codec) {

    TEST_ASSERT(0 != codec);

    struct mockup_codec *mc = (struct mockup_codec *)codec;

    return mc->parameters;
}

/*----------------------------------------------------------------------------*/

static uint32_t mockup_samplerate_hertz(const ov_codec *codec) {

    TEST_ASSERT(0 != codec);

    struct mockup_codec *mc = (struct mockup_codec *)codec;

    uint32_t sr = ov_value_get_number(
        ov_value_pointer_get(mc->parameters, "/" OV_KEY_SAMPLE_RATE_HERTZ));

    if (0 == sr) {
        return OV_DEFAULT_SAMPLERATE;
    }

    return sr;
}

/*----------------------------------------------------------------------------*/

ov_codec *mockup_codec_create(uint32_t ssid, const ov_value *parameters) {

    UNUSED(ssid);

    if (0 == parameters)
        return 0;

    struct mockup_codec *mc = calloc(1, sizeof(struct mockup_codec));

    ov_value_copy((void **)&mc->parameters, parameters);
    TEST_ASSERT(0 != mc->parameters);

    ov_codec *c = &mc->public;
    c->type_id = mockup_type_id;
    c->type = MOCKUP_MAGIC_NUMBER;

    c->decode = mockup_decode;
    c->encode = mockup_encode;

    c->free = mockup_free;

    c->get_parameters = mockup_parameters;
    c->get_samplerate_hertz = mockup_samplerate_hertz;

    return &mc->public;
}

/*****************************************************************************
                                    MOCKUP 2
 ****************************************************************************/

#define MOCKUP_2_MAGIC_NUMBER 0x12345678

static char const *mockup_2_type_id(const ov_codec *codec) { UNUSED(codec); return "mockup_2"; }

/*----------------------------------------------------------------------------*/

ov_codec *mockup_2_codec_create(uint32_t ssid,
                                const ov_value *parameters) {

    if (0 == parameters)
        return 0;

    ov_codec *c = mockup_codec_create(ssid, parameters);
    TEST_ASSERT(0 != c);

    c->type = MOCKUP_2_MAGIC_NUMBER;
    c->type_id = mockup_2_type_id;

    return c;
}

/*****************************************************************************
                                    MOCKUP 3
 ****************************************************************************/

#define MOCKUP_3_MAGIC_NUMBER 0x87654321

static char const *mockup_3_type_id(const ov_codec *codec) { UNUSED(codec); return "mockup_3"; }

/*----------------------------------------------------------------------------*/

ov_codec *mockup_3_codec_create(uint32_t ssid,
                                const ov_value *parameters) {

    if (0 == parameters)
        return 0;

    ov_codec *c = mockup_codec_create(ssid, parameters);
    TEST_ASSERT(0 != c);

    c->type = MOCKUP_3_MAGIC_NUMBER;
    c->type_id = mockup_3_type_id;

    return c;
}

/* Built by the makefile along with the tests */
#define TEST_PLUGIN_DIR OPENVOCS_ROOT "/build/test/ov_codec/plugins/"
#define TEST_PLUGIN_SO TEST_PLUGIN_DIR "ov_codec_test_plugin.so"

/* Without /proc (e.g. macOS) a plugin is only loaded if no directory above it
 * is writable by others than root and this user. A tree checked out below
 * such a directory (e.g. /private/tmp) cannot load the test plugin at all:
 * the tests which need it are skipped there. */
static bool test_plugin_loadable(char const *test) {

    /* Built with group or world write (e.g. by hand under umask 002, the
     * makefile sets 0755): refused by plugin_file_is_trusted */
    struct stat st = {0};
    if ((0 != stat(TEST_PLUGIN_SO, &st)) || !plugin_file_is_trusted(&st)) {
        testrun_log("%s skipped: %s is missing, or no regular file of root or "
                    "this user, or others may write to it",
                    test, TEST_PLUGIN_SO);
        return false;
    }

    if (0 == access("/proc/self/fd", F_OK)) return true;
    if (plugin_dirs_are_trusted(TEST_PLUGIN_SO)) return true;

    testrun_log("%s skipped: %s cannot be loaded, a directory above it is "
                "writable by others than root and this user (and there is "
                "no /proc)",
                test, TEST_PLUGIN_SO);
    return false;
}

#define SKIP_UNLESS_PLUGIN_LOADABLE()                                          \
    do {                                                                       \
        if (!test_plugin_loadable(__func__))                                   \
            return testrun_log_skipped("the test plugin cannot be loaded");    \
    } while (0)

/*****************************************************************************
                                JSON TEST CODEC
 ****************************************************************************/

struct json_test_codec {

    ov_codec codec;
    ov_value *json;
};

ov_value *json_test_codec_get_parameters(const ov_codec *codec) {

    struct json_test_codec *jtc = (struct json_test_codec *)codec;

    char *json_string = ov_value_json_encode(jtc->json);
    ov_value *json = ov_value_json_decode(json_string);
    free(json_string);

    return json;
}

/*----------------------------------------------------------------------------*/

ov_codec *json_test_codec_free(ov_codec *codec) {

    if (0 == codec)
        return 0;

    struct json_test_codec *jtc = (struct json_test_codec *)codec;

    if (jtc->json)
        jtc->json = ov_value_free(jtc->json);

    free(codec);

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_codec *mockup_codec_create_json(uint32_t ssid,
                                   const ov_value *parameters) {

    UNUSED(ssid);

    struct json_test_codec *jtc = calloc(1, sizeof(struct json_test_codec));

    ov_codec *codec = (ov_codec *)jtc;

    codec->type = 0xff00ee11;
    codec->get_parameters = json_test_codec_get_parameters;
    codec->free = json_test_codec_free;

    char *json_string = ov_value_json_encode(parameters);
    jtc->json = ov_value_json_decode(json_string);
    free(json_string);
    json_string = 0;

    return codec;
}

/******************************************************************************
 *  TESTS
 ******************************************************************************/

int test_ov_codec_factory_create(void) {

    ov_codec_factory *factory = ov_codec_factory_create();
    testrun(0 != factory);

    ov_codec_factory_free(factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_create_standard(void) {

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    ov_codec *codec =
        ov_codec_factory_get_codec(factory, ov_codec_raw_id(), 0, 0);

    testrun(0 == strncmp(ov_codec_raw_id(), (char *)codec->type_id(codec), 4));

    codec = ov_codec_free(codec);

    codec =
        ov_codec_factory_get_codec(factory, ov_codec_pcm16_signed_id(), 0, 0);
    testrun(0 != codec);

    codec = ov_codec_free(codec);

    codec = ov_codec_factory_get_codec(factory, ov_codec_opus_id(), 0, 0);
    testrun(0 != codec);

    codec = ov_codec_free(codec);

    codec = ov_codec_factory_get_codec(factory, ov_codec_g711_id(), 0, 0);
    testrun(0 != codec);

    testrun(0 == strncmp(ov_codec_g711_id(), codec->type_id(codec), 4));

    testrun(0 != codec->resampling);

    codec = ov_codec_free(codec);
    ov_codec_factory_free(factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_free(void) {

    testrun(0 == ov_codec_factory_free(0));

    ov_codec_factory *factory = ov_codec_factory_create();
    testrun(0 != factory);

    testrun(0 == ov_codec_factory_free(factory));

    factory = ov_codec_factory_create();
    testrun(0 != factory);

    /* A factory with codecs installed: freed with all its entries (the
     * leak check of the test run sees what is left) */

    testrun(0 == ov_codec_factory_install_codec(factory, "one",
                                                mockup_codec_create_json));
    testrun(0 == ov_codec_factory_install_codec(factory, "two",
                                                mockup_codec_create_json));
    // replaced: the entry is used again, not added
    testrun(mockup_codec_create_json ==
            ov_codec_factory_install_codec(factory, "one",
                                           mockup_codec_create_json));

    testrun(0 == ov_codec_factory_free(factory));

    /* The standard factory, and a codec of it which outlives it: the
     * built-in codecs are not made of memory of the factory */

    factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    ov_codec *codec =
        ov_codec_factory_get_codec(factory, ov_codec_pcm16_signed_id(), 1, 0);
    testrun(0 != codec);

    testrun(0 == ov_codec_factory_free(factory));

    testrun(0 == ov_codec_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_find_entry(void) {

    /* Thats an internal function, therefore we use internals for testing
     * this function ...*/

    const char *KEY = "TEST KEY";
    const char *KEY_2 = "TEST KEY 2";
    const char *KEY_3 = "TEST KEY 3";

    testrun(0 == find_entry(0, KEY));

    codec_entry *list = calloc(1, sizeof(codec_entry));

    testrun(0 == find_entry(0, KEY));

    codec_entry *e = calloc(1, sizeof(codec_entry));
    e->codec_name = strdup(KEY);
    list->next = e;

    testrun(list == find_entry(list, KEY));
    testrun(0 == find_entry(list, KEY_2));

    e = calloc(1, sizeof(codec_entry));
    e->codec_name = strdup(KEY_2);
    e->next = list->next;
    list->next = e;

    testrun(list->next == find_entry(list, KEY));
    testrun(list == find_entry(list, KEY_2));
    testrun(0 == find_entry(list, KEY_3));

    /* different search order ... */

    testrun(list == find_entry(list, KEY_2));
    testrun(0 == find_entry(list, KEY_3));
    testrun(list->next == find_entry(list, KEY));

    free(list->next->codec_name);
    list->next->codec_name = strdup(KEY_3);

    testrun(list->next == find_entry(list, KEY));
    testrun(0 == find_entry(list, KEY_2));
    testrun(list == find_entry(list, KEY_3));

    /* different search order ... */

    testrun(list == find_entry(list, KEY_3));
    testrun(0 == find_entry(list, KEY_2));
    testrun(list->next == find_entry(list, KEY));

    e = calloc(1, sizeof(codec_entry));
    e->codec_name = strdup(KEY_2);
    e->next = list->next;
    list->next = e;

    testrun(list->next == find_entry(list, KEY_3));
    testrun(list == find_entry(list, KEY_2));
    testrun(list->next->next == find_entry(list, KEY));

    testrun(0 == ov_codec_factory_free(list));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_install_codec(void) {

    const char *STRING = "testName";
    const char *STRING_2 = "testName2";
    const char *STRING_3 = "testName3";

    ov_codec_factory *factory = ov_codec_factory_create();

    testrun(0 == ov_codec_factory_install_codec(0, 0, 0));
    testrun(0 == find_entry(g_factory, STRING));

    testrun(0 == ov_codec_factory_install_codec(factory, 0, 0));
    testrun(0 == find_entry(g_factory, STRING));

    testrun(0 == ov_codec_factory_install_codec(factory, STRING, 0));
    testrun(0 == find_entry(g_factory, STRING));

    testrun(0 == ov_codec_factory_install_codec(0, STRING, 0));
    testrun(0 == find_entry(g_factory, STRING));

    /* Test global factory */

    testrun(0 ==
            ov_codec_factory_install_codec(0, STRING, mockup_codec_create));

    codec_entry *entry = find_entry(g_factory, STRING);
    testrun(0 != entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);
    entry = 0;

    testrun(mockup_codec_create ==
            ov_codec_factory_install_codec(0, STRING, mockup_codec_create));

    /* Test with dedicated factory */

    testrun(0 == ov_codec_factory_install_codec(factory, STRING,
                                                mockup_codec_create));

    testrun(0 == find_entry(factory, STRING_2));
    testrun(0 == find_entry(factory, STRING_3));

    entry = find_entry(factory, STRING);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    testrun(mockup_codec_create == ov_codec_factory_install_codec(
                                       factory, STRING, mockup_codec_create));

    testrun(0 == find_entry(factory, STRING_2));
    testrun(0 == find_entry(factory, STRING_3));

    entry = find_entry(g_factory, STRING);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    /* install 2nd codec generator */

    testrun(0 == ov_codec_factory_install_codec(factory, STRING_2,
                                                mockup_2_codec_create));

    entry = find_entry(factory, STRING);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    entry = find_entry(factory, STRING_2);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_2_codec_create);

    testrun(0 == find_entry(factory, STRING_3));

    testrun(mockup_codec_create == ov_codec_factory_install_codec(
                                       factory, STRING, mockup_codec_create));
    /* Now, replace old codec creator by new one, return old one */
    testrun(
        mockup_2_codec_create ==
        ov_codec_factory_install_codec(factory, STRING_2, mockup_codec_create));

    entry = find_entry(factory, STRING);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    entry = find_entry(factory, STRING_2);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    testrun(0 == find_entry(factory, STRING_3));

    /* Add a third codec generator */

    testrun(0 == ov_codec_factory_install_codec(factory, STRING_3,
                                                mockup_3_codec_create));

    entry = find_entry(factory, STRING);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    entry = find_entry(factory, STRING_2);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    entry = find_entry(factory, STRING_3);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_3_codec_create);

    testrun(mockup_codec_create == ov_codec_factory_install_codec(
                                       factory, STRING, mockup_2_codec_create));
    testrun(mockup_codec_create == ov_codec_factory_install_codec(
                                       factory, STRING_2, mockup_codec_create));

    entry = find_entry(factory, STRING);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_2_codec_create);

    entry = find_entry(factory, STRING_2);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_codec_create);

    entry = find_entry(factory, STRING_3);
    testrun(entry);
    testrun(entry->next->get_codec_for == mockup_3_codec_create);

    testrun(0 == ov_codec_factory_free(factory));
    testrun(0 == ov_codec_factory_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_get_codec(void) {

    const char *CODEC_NAME_1 = "CODEC 1";
    const char *CODEC_NAME_2 = "CODEC 2";
    const char *CODEC_NAME_3 = "CODEC 3";

    testrun(0 == ov_codec_factory_get_codec(0, 0, 0, 0));

    ov_codec_factory *factory = ov_codec_factory_create();
    testrun(0 == ov_codec_factory_get_codec(factory, 0, 0, 0));
    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_1, 0, 0));
    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_1, 12, 0));

    testrun(0 == ov_codec_factory_install_codec(factory, CODEC_NAME_1,
                                                mockup_codec_create));

    testrun(0 == ov_codec_factory_get_codec(factory, 0, 0, 0));
    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_1, 0, 0));

    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_1, 12, 0));
    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_2, 12, 0));
    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_3, 12, 0));

    ov_value *cparams = ov_value_object();
    TEST_ASSERT(0 != cparams);

    ov_codec *c =
        ov_codec_factory_get_codec(factory, CODEC_NAME_1, 12, cparams);
    cparams = ov_value_free(cparams);

    testrun(MOCKUP_MAGIC_NUMBER == c->type);
    testrun(OV_DEFAULT_SAMPLERATE == ov_codec_get_samplerate_hertz(c));
    testrun(0 == c->resampling);

    c = ov_codec_free(c);
    testrun(0 == c);

    /*-----------------------------------------------------------------------*/

    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_2, 12, 0));
    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_3, 12, 0));

    testrun(0 == ov_codec_factory_install_codec(factory, CODEC_NAME_3,
                                                mockup_3_codec_create));

    cparams = ov_value_object();
    TEST_ASSERT(0 != cparams);

    c = ov_codec_factory_get_codec(factory, CODEC_NAME_3, 12, cparams);
    cparams = ov_value_free(cparams);

    testrun(MOCKUP_3_MAGIC_NUMBER == c->type);
    testrun(OV_DEFAULT_SAMPLERATE == ov_codec_get_samplerate_hertz(c));
    testrun(0 == c->resampling);

    c = ov_codec_free(c);
    testrun(0 == c);

    /*-----------------------------------------------------------------------*/

    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_2, 12, 0));

    cparams = ov_value_object();
    TEST_ASSERT(0 != cparams);

    c = ov_codec_factory_get_codec(factory, CODEC_NAME_1, 12, cparams);
    cparams = ov_value_free(cparams);

    testrun(MOCKUP_MAGIC_NUMBER == c->type);
    testrun(OV_DEFAULT_SAMPLERATE == ov_codec_get_samplerate_hertz(c));
    testrun(0 == c->resampling);

    c = ov_codec_free(c);
    testrun(0 == c);

    /*------------------------------------------------------------------------*/
    /* Check with different samplerate - resampling enabled ? */

    testrun(0 == ov_codec_factory_get_codec(factory, CODEC_NAME_2, 12, 0));

    char const *cparams_16kHz_str = "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":16000}";

    cparams =
        ov_value_json_parse(cparams_16kHz_str, strlen(cparams_16kHz_str), ov_value_config_default(), NULL);

    TEST_ASSERT(0 != cparams);

    c = ov_codec_factory_get_codec(factory, CODEC_NAME_1, 12, cparams);
    cparams = ov_value_free(cparams);

    testrun(MOCKUP_MAGIC_NUMBER == c->type);
    testrun(16000 == ov_codec_get_samplerate_hertz(c));
    testrun(0 != c->resampling);

    c = ov_codec_free(c);
    testrun(0 == c);

    /*-----------------------------------------------------------------------*/

    testrun(0 == ov_codec_factory_free(factory));

    /* Check with global factory */
    cparams =
        ov_value_json_parse(cparams_16kHz_str, strlen(cparams_16kHz_str), ov_value_config_default(), NULL);
    TEST_ASSERT(0 != cparams);

    testrun(0 == ov_codec_factory_get_codec(0, CODEC_NAME_1, 12, cparams));

    testrun(0 == ov_codec_factory_install_codec(0, CODEC_NAME_1,
                                                mockup_codec_create));

    c = ov_codec_factory_get_codec(0, CODEC_NAME_1, 12, cparams);
    cparams = ov_value_free(cparams);

    testrun(MOCKUP_MAGIC_NUMBER == c->type);
    testrun(16000 == ov_codec_get_samplerate_hertz(c));
    testrun(0 != c->resampling);

    c = ov_codec_free(c);
    testrun(0 == c);

    testrun(0 == ov_codec_factory_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_get_codec_from_value(void) {

    const char *CODEC_NAME = "JSON_CODEC";

    ov_codec_factory *factory = ov_codec_factory_create();

    testrun(0 == ov_codec_factory_install_codec(factory, CODEC_NAME,
                                                mockup_codec_create_json));

    ov_value *json = ov_value_object();

    ov_value *codec_name = ov_value_string(CODEC_NAME);
    testrun(0 != codec_name);

    ov_value_object_set(json, OV_KEY_CODEC, codec_name);
    codec_name = 0;

    ov_value *additional_param = ov_value_string("naftagn");
    testrun(0 != additional_param);

    ov_value_object_set(json, "cthulhu", additional_param);
    additional_param = 0;

    ov_codec *codec = ov_codec_factory_get_codec_from_value(factory, json, 0);

    testrun(0 == ov_codec_factory_free(factory));
    json = ov_value_free(json);

    testrun(0 != codec);

    json = codec->get_parameters(codec);
    testrun(0 != json);

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    testrun(2 == ov_value_object_count(json));

    json = ov_value_free(json);

    factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    json = ov_value_object();

    codec_name = ov_value_string(ov_codec_g711_id());
    testrun(0 != codec_name);

    ov_value_object_set(json, OV_KEY_CODEC, codec_name);
    codec_name = 0;

    additional_param = ov_value_string("alas_my_ass");
    testrun(0 != additional_param);

    ov_value_object_set(json, "fire_in_the_hole", additional_param);
    additional_param = 0;

    codec = ov_codec_factory_get_codec_from_value(factory, json, 0);
    testrun(0 != codec);

    testrun(0 == ov_codec_factory_free(factory));
    json = ov_value_free(json);

    json = codec->get_parameters(codec);
    testrun(0 != json);

    testrun(1 == ov_value_object_count(json));

    json = ov_value_free(json);
    testrun(0 == json);

    codec = ov_codec_free(codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_install_codec_from_so(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    char const *invalid_so = OPENVOCS_ROOT "/build/lib/ov_base.so";

    ov_codec_factory *f = ov_codec_factory_create();

    ov_result res = {0};

    testrun(!ov_codec_factory_install_codec_from_so(0, 0, 0));
    testrun(!ov_codec_factory_install_codec_from_so(f, 0, 0));
    testrun(!ov_codec_factory_install_codec_from_so(0, invalid_so, 0));
    testrun(!ov_codec_factory_install_codec_from_so(f, invalid_so, 0));

    testrun(!ov_codec_factory_install_codec_from_so(0, 0, &res));

    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    testrun(!ov_codec_factory_install_codec_from_so(f, 0, &res));

    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    testrun(!ov_codec_factory_install_codec_from_so(0, invalid_so, &res));

    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    testrun(!ov_codec_factory_install_codec_from_so(f, invalid_so, &res));

    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    // A shared object without the plugin hooks is no codec - not even our
    // own library
    char const *no_plugin_so = OPENVOCS_ROOT "/build/lib/libov_codec2.so";

    testrun(!ov_codec_factory_install_codec_from_so(f, no_plugin_so, &res));
    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    // Now try with proper SO: The plugin which is built along with the tests
    char const *raw_so = TEST_PLUGIN_SO;

    testrun(!ov_codec_factory_install_codec_from_so(0, 0, 0));
    testrun(!ov_codec_factory_install_codec_from_so(f, 0, 0));

    /*************************************************************************
                         Successful codec registration
     ************************************************************************/

    testrun(ov_codec_factory_install_codec_from_so(0, raw_so, 0));

    ov_value *params = ov_value_object();

    char const *test_codec = "test_codec";

    ov_codec *raw = ov_codec_factory_get_codec(0, test_codec, 132, params);

    testrun(0 != raw);

    raw = ov_codec_free(raw);

    /*************************************************************************
                                  Should fail
     ************************************************************************/

    testrun(!ov_codec_factory_install_codec_from_so(0, 0, &res));

    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    testrun(!ov_codec_factory_install_codec_from_so(f, 0, &res));

    testrun(res.error_code != OV_ERROR_NOERROR);
    ov_result_clear(&res);

    /*************************************************************************
                Register already registered codec should succeed
     ************************************************************************/

    testrun(ov_codec_factory_install_codec_from_so(0, raw_so, &res));

    testrun(res.error_code == OV_ERROR_NOERROR);
    ov_result_clear(&res);

    // We should be able to create a codec for 'raw' still
    raw = ov_codec_factory_get_codec(0, test_codec, 132, params);
    testrun(0 != raw);

    raw = ov_codec_free(raw);

    /*************************************************************************
              Try actually retrieving codec from dedicated factory
     ************************************************************************/

    testrun(0 == ov_codec_factory_get_codec(f, test_codec, 132, params));

    testrun(ov_codec_factory_install_codec_from_so(f, raw_so, 0));

    raw = ov_codec_factory_get_codec(f, test_codec, 132, params);
    testrun(0 != raw);

    raw = ov_codec_free(raw);
    f = ov_codec_factory_free(f);

    // Load again with res provided

    f = ov_codec_factory_create();
    testrun(0 == ov_codec_factory_get_codec(f, test_codec, 132, params));

    testrun(0 == ov_codec_factory_get_codec(f, test_codec, 132, params));
    testrun(ov_codec_factory_install_codec_from_so(f, raw_so, &res));
    testrun(OV_ERROR_NOERROR == res.error_code);

    raw = ov_codec_factory_get_codec(f, test_codec, 132, params);
    testrun(0 != raw);

    raw = ov_codec_free(raw);
    f = ov_codec_factory_free(f);

    /*************************************************************************
     check wether the codec is properly installed into global factory again
     ************************************************************************/

    ov_codec_factory_free(0);

    testrun(0 == ov_codec_factory_get_codec(0, test_codec, 132, params));

    testrun(0 == ov_codec_factory_get_codec(0, test_codec, 132, params));
    testrun(ov_codec_factory_install_codec_from_so(0, raw_so, &res));
    testrun(OV_ERROR_NOERROR == res.error_code);

    raw = ov_codec_factory_get_codec(0, test_codec, 132, params);
    testrun(0 != raw);

    params = ov_value_free(params);
    raw = ov_codec_free(raw);
    ov_codec_factory_free(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_factory_install_codec_from_so_dir(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    testrun(0 > ov_codec_factory_install_codec_from_so_dir(0, 0, 0));

    ov_codec_factory *f = ov_codec_factory_create();

    testrun(0 > ov_codec_factory_install_codec_from_so_dir(f, 0, 0));

    ov_value *params = ov_value_object();
    char const *test_codec = "test_codec";
    // No plugins amongst our libraries
    char const *lib_dir = OPENVOCS_ROOT "/build/lib/";
    testrun(0 == ov_codec_factory_install_codec_from_so_dir(f, lib_dir, 0));

    char const *so_dir = TEST_PLUGIN_DIR;

    testrun(0 == ov_codec_factory_get_codec(0, test_codec, 132, params));

    testrun(1 == ov_codec_factory_install_codec_from_so_dir(f, so_dir, 0));

    ov_codec *codec = ov_codec_factory_get_codec(f, test_codec, 132, params);

    testrun(0 != codec);

    codec = ov_codec_free(codec);
    params = ov_value_free(params);
    f = ov_codec_factory_free(f);

    // The global factory must always be destroyed since it might have been
    // created implicitly (as in here) by other calls
    ov_codec_factory_free(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_free_global_factory(void) {

    /* Freeing the global factory must work whether there is one or not */

    testrun(0 == ov_codec_factory_free(0));
    testrun(0 == ov_codec_factory_free(0));

    ov_codec *codec = ov_codec_factory_get_codec(0, ov_codec_raw_id(), 1, 0);
    testrun(0 != codec);
    codec = ov_codec_free(codec);

    testrun(0 == ov_codec_factory_free(0));
    testrun(0 == ov_codec_factory_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_g711_via_factory(void) {

    /* G.711 runs at 8k, we run at 48k: The factory must set up resampling */

    ov_codec_factory *f = ov_codec_factory_create_standard();
    testrun(0 != f);

    ov_codec *codec = ov_codec_factory_get_codec(f, ov_codec_g711_id(), 1, 0);
    testrun(0 != codec);

    int16_t pcm[960] = {0};
    uint8_t encoded[960] = {0};
    int16_t decoded[960] = {0};

    for (size_t frame = 0; frame < 5; ++frame) {

        // 20ms at 48k -> 160 samples at 8k -> 160 bytes
        testrun(160 == ov_codec_encode(codec, (uint8_t *)pcm, sizeof(pcm),
                                       encoded, sizeof(encoded)));

        // and back to 20ms at 48k
        testrun((int32_t)sizeof(decoded) ==
                ov_codec_decode(codec, frame, encoded, 160, (uint8_t *)decoded,
                                sizeof(decoded)));
    }

    // 150ms within one RTP frame - longer than our usual frame
    uint8_t long_payload[1200];
    memset(long_payload, 0xff, sizeof(long_payload));

    const size_t long_decoded_bytes = 1200 * 6 * sizeof(int16_t);
    uint8_t *long_decoded = calloc(1, long_decoded_bytes);

    testrun((int32_t)long_decoded_bytes ==
            ov_codec_decode(codec, 6, long_payload, sizeof(long_payload),
                            long_decoded, long_decoded_bytes));

    free(long_decoded);

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void sine(int16_t *pcm, size_t samples, size_t offset) {

    for (size_t i = 0; i < samples; ++i) {
        // a triangle: no libm required
        int32_t phase = (int32_t)((offset + i) % 96);
        int32_t value = (phase < 48) ? (phase - 24) : (72 - phase);
        pcm[i] = (int16_t)(value * 1000);
    }
}

/*----------------------------------------------------------------------------*/

int test_failed_encode_changes_nothing(void) {

    /* The resampler took the samples before the codec refused the size of
     * its output: the next call went on behind them */

    ov_codec_factory *f = ov_codec_factory_create_standard();
    testrun(0 != f);

    ov_codec *failed = ov_codec_factory_get_codec(f, ov_codec_g711_id(), 1, 0);
    ov_codec *clean = ov_codec_factory_get_codec(f, ov_codec_g711_id(), 2, 0);
    testrun(0 != failed);
    testrun(0 != clean);

    int16_t pcm[960] = {0};
    uint8_t a[200] = {0};
    uint8_t b[200] = {0};

    for (size_t frame = 0; frame < 4; ++frame) {

        sine(pcm, 960, frame * 960);

        // 160 octets required
        testrun(0 > ov_codec_encode(failed, (uint8_t *)pcm, sizeof(pcm), a,
                                    159));
        testrun(0 > ov_codec_encode(failed, (uint8_t *)pcm, sizeof(pcm), 0,
                                    sizeof(a)));

        testrun(160 == ov_codec_encode(failed, (uint8_t *)pcm, sizeof(pcm), a,
                                       sizeof(a)));
        testrun(160 == ov_codec_encode(clean, (uint8_t *)pcm, sizeof(pcm), b,
                                       sizeof(b)));
        testrun(0 == memcmp(a, b, 160));
    }

    failed = ov_codec_free(failed);
    clean = ov_codec_free(clean);

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_failed_decode_changes_nothing(void) {

    /* The codec decoded (its decoder state and last sequence number went
     * on) before the resampled PCM was found not to fit */

    ov_codec_factory *f = ov_codec_factory_create_standard();
    testrun(0 != f);

    ov_value *parameters = ov_value_object();
    testrun(ov_value_object_set(parameters, OV_KEY_SAMPLE_RATE_HERTZ,
                                ov_value_number(16000)));

    ov_codec *encoder =
        ov_codec_factory_get_codec(f, ov_codec_opus_id(), 1, parameters);
    ov_codec *failed =
        ov_codec_factory_get_codec(f, ov_codec_opus_id(), 2, parameters);
    ov_codec *clean =
        ov_codec_factory_get_codec(f, ov_codec_opus_id(), 3, parameters);

    parameters = ov_value_free(parameters);

    testrun(0 != encoder);
    testrun(0 != failed);
    testrun(0 != clean);
    testrun(0 != failed->resampling);

    int16_t pcm[1920] = {0};
    uint8_t payload[1500] = {0};
    int16_t a[4000] = {0};
    int16_t b[4000] = {0};

    size_t sent = 0;
    size_t decoded = 0;

    for (uint16_t seq = 1; seq < 10; ++seq) {

        /* 20 ms at 48k are 320 samples at 16k, but the resampler might
         * make 319 or 321 of them: encode what is due */
        sine(pcm, 960, sent);
        sent += 960;

        int32_t octets = ov_codec_encode(encoder, (uint8_t *)pcm,
                                         960 * sizeof(int16_t), payload,
                                         sizeof(payload));
        if (0 >= octets) continue;
        ++decoded;

        /* 960 samples at 48k do not fit 400 - the 320 samples at 16k the
         * codec decodes did */
        testrun(0 > ov_codec_decode(failed, seq, payload, (size_t)octets,
                                    (uint8_t *)a, 400 * sizeof(int16_t)));

        int32_t got_a = ov_codec_decode(failed, seq, payload, (size_t)octets,
                                        (uint8_t *)a, sizeof(a));
        int32_t got_b = ov_codec_decode(clean, seq, payload, (size_t)octets,
                                        (uint8_t *)b, sizeof(b));

        testrun(0 < got_a);
        testrun(got_a == got_b);
        testrun(0 == memcmp(a, b, (size_t)got_a));
    }

    testrun(9 == decoded);

    encoder = ov_codec_free(encoder);
    failed = ov_codec_free(failed);
    clean = ov_codec_free(clean);

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_replace_so_codec_in_use(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    /* A codec created from a shared object must stay usable if its entry in
     * the factory is replaced */

    char const *raw_so = TEST_PLUGIN_SO;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    testrun(ov_codec_factory_install_codec_from_so(f, raw_so, 0));

    ov_codec *codec = ov_codec_factory_get_codec(f, "test_codec", 1, 0);
    testrun(0 != codec);

    testrun(ov_codec_factory_install_codec_from_so(f, raw_so, 0));
    testrun(ov_codec_factory_install_codec_from_so(f, raw_so, 0));

    /* The generator of a replaced shared object is not handed out: its
     * code may be unloaded with the replacement. The one of a built in
     * codec is. */
    testrun(0 == ov_codec_factory_install_codec(f, "test_codec",
                                                mockup_codec_create_json));
    testrun(mockup_codec_create_json ==
            ov_codec_factory_install_codec(f, "test_codec",
                                           mockup_codec_create_json));

    uint8_t in[] = {1, 2, 3, 4};
    uint8_t out[4] = {0};

    testrun(4 == ov_codec_encode(codec, in, sizeof(in), out, sizeof(out)));
    testrun(0 == memcmp(in, out, sizeof(in)));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#include <pthread.h>

static void *install_and_get(void *arg) {

    ov_codec_factory *f = arg;

    intptr_t failures = 0;

    for (size_t i = 0; i < 2000; ++i) {

        char name[32] = {0};
        snprintf(name, sizeof(name), "codec_%zu", i % 20);

        ov_codec_factory_install_codec(f, name, mockup_codec_create_json);

        ov_codec *codec = ov_codec_factory_get_codec(f, name, 1, 0);

        if (0 == codec) {
            ++failures;
        }

        codec = ov_codec_free(codec);

        codec = ov_codec_factory_get_codec(f, ov_codec_raw_id(), 1, 0);

        if (0 == codec) {
            ++failures;
        }

        codec = ov_codec_free(codec);
    }

    return (void *)failures;
}

/*----------------------------------------------------------------------------*/

int test_concurrent_use(void) {

    /* Several threads install codecs and get codecs - from a factory of
     * their own, and from the global one which the first of them creates */

    ov_codec_factory *factories[] = {ov_codec_factory_create_standard(), 0};

    testrun(0 != factories[0]);

    for (size_t n = 0; n < sizeof(factories) / sizeof(factories[0]); ++n) {

        pthread_t threads[4];

        for (size_t i = 0; i < 4; ++i) {
            testrun(0 == pthread_create(&threads[i], 0, install_and_get,
                                        factories[n]));
        }

        for (size_t i = 0; i < 4; ++i) {

            void *failures = 0;
            testrun(0 == pthread_join(threads[i], &failures));
            testrun(0 == failures);
        }
    }

    testrun(0 == ov_codec_factory_free(factories[0]));
    testrun(0 == ov_codec_factory_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_global_factory_teardown(void) {

    /* That is what is registered for teardown along with the global
     * factory */

    testrun(0 == ov_codec_factory_free(0));
    testrun(0 == g_factory);

    // No global factory: Nothing to do
    free_global_codec_factory();
    testrun(0 == g_factory);

    ov_codec *codec = ov_codec_factory_get_codec(0, ov_codec_raw_id(), 1, 0);
    testrun(0 != codec);
    testrun(0 != g_factory);

    free_global_codec_factory();
    testrun(0 == g_factory);

    // Codecs outlive their factory
    uint8_t in[] = {1, 2, 3, 4};
    uint8_t out[4] = {0};

    testrun(4 == ov_codec_encode(codec, in, sizeof(in), out, sizeof(out)));
    testrun(0 == memcmp(in, out, sizeof(in)));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    // The next one who asks gets a new global factory
    testrun(0 == ov_codec_factory_install_codec(0, "after_teardown",
                                                mockup_codec_create_json));
    testrun(0 != g_factory);
    testrun(0 != find_entry(g_factory, "after_teardown"));
    testrun(0 != find_entry(g_factory, ov_codec_opus_id()));

    testrun(0 == ov_codec_factory_free(0));
    testrun(0 == g_factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_release_dl_ref_locked(void) {

    testrun(0 == release_dl_ref_locked(0));

    int dummy = 0;
    void *handle = &dummy;

    dl_handle_ref *ref = calloc(1, sizeof(dl_handle_ref));
    testrun(0 != ref);

    ref->handle = handle;
    ref->refcount = 2;

    // Still referenced: Nothing to close
    testrun(0 == release_dl_ref_locked(ref));
    testrun(1 == ref->refcount);
    testrun(handle == ref->handle);

    // Last reference: The handle is handed out to be closed, ref is gone
    testrun(handle == release_dl_ref_locked(ref));

    // A reference nobody holds does not underflow
    ref = calloc(1, sizeof(dl_handle_ref));
    testrun(0 != ref);

    ref->handle = handle;
    ref->refcount = 0;

    testrun(handle == release_dl_ref_locked(ref));

    // Nothing to close is fine
    testrun(0 == close_dl_handle(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static plugin_codec_binding *binding_of(ov_codec const *codec) {

    for (plugin_codec_binding *b = g_plugin_bindings; 0 != b; b = b->next) {
        if (b->codec == codec) {
            return b;
        }
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static size_t refusals = 0;

static ov_codec *refuse_to_free(ov_codec *codec) {

    ++refusals;
    return codec;
}

/*----------------------------------------------------------------------------*/

static int test_plugin_codec_free_trampoline(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    testrun(0 == plugin_codec_free_trampoline(0));
    testrun(0 == g_plugin_bindings);

    const size_t dls_before = open_dls;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    testrun(ov_codec_factory_install_codec_from_so(f, TEST_PLUGIN_SO, 0));
    testrun(dls_before + 1 == open_dls);

    codec_entry *entry = find_entry(f, "test_codec");
    testrun(0 != entry);

    dl_handle_ref *ref = entry->next->shared_object_handle;
    testrun(0 != ref);
    testrun(1 == ref->refcount);

    // Codecs of a shared object keep it loaded: They are bound to it
    ov_codec *first = ov_codec_factory_get_codec(f, "test_codec", 1, 0);
    testrun(0 != first);
    testrun(2 == ref->refcount);
    testrun(plugin_codec_free_trampoline == first->free);

    ov_codec *second = ov_codec_factory_get_codec(f, "test_codec", 2, 0);
    testrun(0 != second);
    testrun(3 == ref->refcount);
    testrun(plugin_codec_free_trampoline == second->free);

    plugin_codec_binding *first_binding = binding_of(first);
    plugin_codec_binding *second_binding = binding_of(second);

    testrun(0 != first_binding);
    testrun(0 != second_binding);
    testrun(first_binding != second_binding);
    testrun(ref == first_binding->dl_ref);
    testrun(ref == second_binding->dl_ref);
    testrun(0 != first_binding->orig_free);
    testrun(plugin_codec_free_trampoline != first_binding->orig_free);

    // The newest binding is found first
    testrun(g_plugin_bindings == second_binding);
    testrun(second_binding->next == first_binding);

    // A codec which refuses to be freed stays bound, and keeps its
    // reference to the shared object
    ov_codec *(*orig_free)(ov_codec *) = first_binding->orig_free;
    first_binding->orig_free = refuse_to_free;
    refusals = 0;

    testrun(first == ov_codec_free(first));
    testrun(1 == refusals);
    testrun(first_binding == binding_of(first));
    testrun(second_binding == binding_of(second));
    testrun(3 == ref->refcount);
    testrun(dls_before + 1 == open_dls);

    first_binding->orig_free = orig_free;

    // Not the first one in the list - re-bound codecs go to the front
    testrun(g_plugin_bindings == first_binding);

    testrun(0 == ov_codec_free(second));
    testrun(0 == binding_of(second));
    testrun(first_binding == binding_of(first));
    testrun(g_plugin_bindings == first_binding);
    testrun(0 == first_binding->next);
    testrun(2 == ref->refcount);

    // A codec nobody bound is not ours to free
    ov_value *params = ov_value_object();
    ov_codec *unbound = mockup_codec_create(1, params);
    params = ov_value_free(params);
    testrun(0 != unbound);

    testrun(0 == plugin_codec_free_trampoline(unbound));
    testrun(MOCKUP_MAGIC_NUMBER == unbound->type);
    testrun(first_binding == binding_of(first));
    testrun(2 == ref->refcount);

    // A binding without shared object: The codec is freed, nothing else
    plugin_codec_binding *binding = calloc(1, sizeof(plugin_codec_binding));
    testrun(0 != binding);

    binding->codec = unbound;
    binding->orig_free = mockup_free;
    binding->next = g_plugin_bindings;
    g_plugin_bindings = binding;

    testrun(0 == plugin_codec_free_trampoline(unbound));
    testrun(g_plugin_bindings == first_binding);
    testrun(2 == ref->refcount);
    testrun(dls_before + 1 == open_dls);

    // The factory goes first: The shared object stays for the codec
    f = ov_codec_factory_free(f);
    testrun(0 == f);
    testrun(1 == ref->refcount);
    testrun(dls_before + 1 == open_dls);

    uint8_t in[] = {1, 2, 3, 4};
    uint8_t out[4] = {0};

    testrun(4 == ov_codec_encode(first, in, sizeof(in), out, sizeof(out)));
    testrun(0 == memcmp(in, out, sizeof(in)));

    // ... and is closed with the last codec
    testrun(0 == ov_codec_free(first));
    testrun(0 == g_plugin_bindings);
    testrun(dls_before == open_dls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t zero_rate_codecs_freed = 0;

static uint32_t zero_rate_samplerate_hertz(const ov_codec *codec) {

    UNUSED(codec);
    return 0;
}

static ov_codec *zero_rate_codec_free(ov_codec *codec) {

    ++zero_rate_codecs_freed;
    return json_test_codec_free(codec);
}

static ov_codec *zero_rate_codec_create(uint32_t ssid,
                                        const ov_value *parameters) {

    ov_codec *codec = mockup_codec_create_json(ssid, parameters);
    TEST_ASSERT(0 != codec);

    codec->get_samplerate_hertz = zero_rate_samplerate_hertz;
    codec->free = zero_rate_codec_free;

    return codec;
}

/*----------------------------------------------------------------------------*/

static int test_get_codec_failures(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    const size_t dls_before = open_dls;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    // A codec which cannot be resampled to our rate is no codec we hand out
    testrun(0 == ov_codec_factory_install_codec(f, "zero_rate",
                                                zero_rate_codec_create));

    zero_rate_codecs_freed = 0;
    testrun(0 == ov_codec_factory_get_codec(f, "zero_rate", 1, 0));
    testrun(1 == zero_rate_codecs_freed);
    testrun(0 == f->active_generators);

    // The same with generators which belong to a shared object: The
    // reference taken for the codec is given back
    dl_handle_ref *ref = open_dl_handle(TEST_PLUGIN_SO, 0);
    testrun(0 != ref);
    testrun(1 == ref->refcount);
    testrun(dls_before + 1 == open_dls);

    testrun(codec_factory_install_codec(f, "zero_rate_so",
                                        zero_rate_codec_create, ref, 0));

    testrun(0 == ov_codec_factory_get_codec(f, "zero_rate_so", 1, 0));
    testrun(2 == zero_rate_codecs_freed);
    testrun(1 == ref->refcount);
    testrun(0 == g_plugin_bindings);
    testrun(0 == f->active_generators);

    // Generator which does not yield a codec (the mockup wants parameters)
    dl_handle_ref *ref_2 = open_dl_handle(TEST_PLUGIN_SO, 0);
    testrun(0 != ref_2);
    testrun(dls_before + 2 == open_dls);

    testrun(codec_factory_install_codec(f, "mockup_so", mockup_codec_create,
                                        ref_2, 0));

    testrun(0 == ov_codec_factory_get_codec(f, "mockup_so", 1, 0));
    testrun(1 == ref_2->refcount);
    testrun(0 == g_plugin_bindings);
    testrun(0 == f->active_generators);

    ov_value *params = ov_value_object();
    ov_codec *codec = ov_codec_factory_get_codec(f, "mockup_so", 1, params);
    params = ov_value_free(params);

    testrun(0 != codec);
    testrun(2 == ref_2->refcount);
    testrun(plugin_codec_free_trampoline == codec->free);
    testrun(0 != g_plugin_bindings);
    testrun(codec == g_plugin_bindings->codec);
    testrun(mockup_free == g_plugin_bindings->orig_free);
    testrun(0 == f->active_generators);

    testrun(0 == ov_codec_free(codec));
    testrun(1 == ref_2->refcount);
    testrun(0 == g_plugin_bindings);

    // A built-in generator replaces the one with the shared object: The
    // shared object is closed right away, its generator is not handed out
    ov_codec_generator old = mockup_codec_create;
    testrun(codec_factory_install_codec(f, "mockup_so", mockup_2_codec_create,
                                        0, &old));
    testrun(0 == old);
    testrun(dls_before + 1 == open_dls);

    // ... and the built-in one is handed out, if replaced
    testrun(codec_factory_install_codec(f, "mockup_so", mockup_3_codec_create,
                                        0, &old));
    testrun(mockup_2_codec_create == old);

    // No name, no generator: Nothing installed, no generator handed out
    old = mockup_codec_create;
    testrun(!codec_factory_install_codec(f, 0, mockup_codec_create, 0, &old));
    testrun(0 == old);
    old = mockup_codec_create;
    testrun(!codec_factory_install_codec(f, "no_generator", 0, 0, &old));
    testrun(0 == old);
    testrun(0 == find_entry(f, "no_generator"));

    f = ov_codec_factory_free(f);
    testrun(0 == f);
    testrun(dls_before == open_dls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_free_factory_with_many_shared_objects(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    /* More shared objects than the factory collects in one go */

    const size_t dls_before = open_dls;
    const size_t num = 19;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    for (size_t i = 0; i < num; ++i) {

        char name[32] = {0};
        snprintf(name, sizeof(name), "so_codec_%zu", i);

        dl_handle_ref *ref = open_dl_handle(TEST_PLUGIN_SO, 0);
        testrun(0 != ref);

        testrun(codec_factory_install_codec(f, name, mockup_codec_create_json,
                                            ref, 0));

        codec_entry *entry = find_entry(f, name);
        testrun(0 != entry);
        testrun(ref == entry->next->shared_object_handle);
        testrun(mockup_codec_create_json == entry->next->get_codec_for);
    }

    testrun(dls_before + num == open_dls);

    // An entry without name: No codec, never found, freed with the factory
    testrun(f == new_entry(f, 0));
    testrun(0 != f->next);
    testrun(0 == f->next->codec_name);
    testrun(0 == f->next->get_codec_for);

    testrun(0 != find_entry(f, "so_codec_0"));
    testrun(0 != find_entry(f, "so_codec_18"));
    testrun(0 == find_entry(f, "so_codec_19"));
    testrun(0 == find_entry(f, ""));
    testrun(0 == find_entry(f, 0));
    testrun(0 == ov_codec_factory_get_codec(f, "", 1, 0));

    // A codec keeps one of the shared objects
    ov_codec *codec = ov_codec_factory_get_codec(f, "so_codec_7", 1, 0);
    testrun(0 != codec);
    testrun(plugin_codec_free_trampoline == codec->free);

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    testrun(dls_before + 1 == open_dls);

    testrun(0 == ov_codec_free(codec));
    testrun(dls_before == open_dls);
    testrun(0 == g_plugin_bindings);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

static atomic_int slow_generator_entered = 0;
static atomic_int slow_generator_done = 0;

static void sleep_usecs(long usecs) {

    struct timespec ts = {.tv_sec = 0, .tv_nsec = usecs * 1000};
    nanosleep(&ts, 0);
}

static ov_codec *slow_codec_create(uint32_t ssid,
                                   const ov_value *parameters) {

    atomic_store(&slow_generator_entered, 1);

    sleep_usecs(5000);

    ov_codec *codec = mockup_codec_create_json(ssid, parameters);

    atomic_store(&slow_generator_done, 1);

    return codec;
}

static void *get_slow_codec(void *arg) {

    return ov_codec_factory_get_codec(arg, "slow", 1, 0);
}

/*----------------------------------------------------------------------------*/

static int test_free_waits_for_generators(void) {

    /* A factory is not freed under a generator which is still at work */

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    testrun(0 ==
            ov_codec_factory_install_codec(f, "slow", slow_codec_create));

    atomic_store(&slow_generator_entered, 0);
    atomic_store(&slow_generator_done, 0);

    pthread_t thread;
    testrun(0 == pthread_create(&thread, 0, get_slow_codec, f));

    for (size_t i = 0; (i < 20000) && !atomic_load(&slow_generator_entered);
         ++i) {
        sleep_usecs(100);
    }

    testrun(1 == atomic_load(&slow_generator_entered));

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    testrun(1 == atomic_load(&slow_generator_done));

    void *result = 0;
    testrun(0 == pthread_join(thread, &result));

    ov_codec *codec = result;
    testrun(0 != codec);
    testrun(json_test_codec_free == codec->free);

    testrun(0 == ov_codec_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_codec_factory *factory_freed_by_generator = 0;

static ov_codec *codec_create_frees_other_factory(uint32_t ssid,
                                                  const ov_value *parameters) {

    factory_freed_by_generator =
        ov_codec_factory_free(factory_freed_by_generator);

    return mockup_codec_create_json(ssid, parameters);
}

/*----------------------------------------------------------------------------*/

static int test_free_waits_for_own_generators_only(void) {

    /* The generators which are at work are counted for each factory: who
     * frees a factory waits for the generators of that one. With one
     * count for all, a generator which freed another factory waited for
     * itself. */

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    factory_freed_by_generator = ov_codec_factory_create();
    testrun(0 != factory_freed_by_generator);

    testrun(0 == ov_codec_factory_install_codec(
                     factory_freed_by_generator, "slow", slow_codec_create));
    testrun(0 == ov_codec_factory_install_codec(
                     f, "frees", codec_create_frees_other_factory));

    /* It is the end of the test instead of a test which never ends */
    alarm(20);

    ov_codec *codec = ov_codec_factory_get_codec(f, "frees", 1, 0);

    alarm(0);

    testrun(0 != codec);
    testrun(0 == factory_freed_by_generator);
    testrun(0 == f->active_generators);

    testrun(0 == ov_codec_free(codec));
    testrun(0 == ov_codec_factory_free(f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_codec *codec_which_refused = 0;

static ov_codec *zero_rate_codec_refuse_free(ov_codec *codec) {

    codec_which_refused = codec;
    return codec;
}

static ov_codec *zero_rate_refusing_codec_create(uint32_t ssid,
                                                 const ov_value *parameters) {

    ov_codec *codec = zero_rate_codec_create(ssid, parameters);
    codec->free = zero_rate_codec_refuse_free;

    return codec;
}

/*----------------------------------------------------------------------------*/

static int test_get_codec_refusing_free(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    /* A codec which cannot be resampled is freed and not handed out. If
     * its free refused, the codec was handed out nevertheless: without
     * resampler, it took our PCM as if it had its own sample rate. */

    const size_t dls_before = open_dls;
    const size_t refused_before = ov_codec_factory_refused_codecs();

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    testrun(0 == ov_codec_factory_install_codec(
                     f, "refuses", zero_rate_refusing_codec_create));

    /* A codec which is handed out, one which was freed, and no codec at
     * all are not counted */
    testrun(0 == ov_codec_factory_install_codec(f, "zero_rate",
                                                zero_rate_codec_create));
    testrun(0 == ov_codec_factory_get_codec(f, "zero_rate", 1, 0));
    testrun(0 == ov_codec_factory_get_codec(f, "unknown", 1, 0));
    testrun(refused_before == ov_codec_factory_refused_codecs());

    codec_which_refused = 0;

    ov_codec *codec = ov_codec_factory_get_codec(f, "refuses", 1, 0);

    // It is still there, hence it is ours to free
    ov_codec *refused = codec_which_refused;
    testrun(0 != refused);
    testrun(0 == json_test_codec_free(refused));

    testrun(0 == codec);
    testrun(0 == f->active_generators);

    // nobody has the codec: that there is one is counted
    testrun(refused_before + 1 == ov_codec_factory_refused_codecs());

    /* The same from a shared object: the codec which is still there is
     * made of its code, the reference taken for the codec is kept. */

    dl_handle_ref *ref = open_dl_handle(TEST_PLUGIN_SO, 0);
    testrun(0 != ref);
    testrun(1 == ref->refcount);

    testrun(codec_factory_install_codec(
        f, "refuses_so", zero_rate_refusing_codec_create, ref, 0));

    codec_which_refused = 0;

    codec = ov_codec_factory_get_codec(f, "refuses_so", 1, 0);

    refused = codec_which_refused;
    testrun(0 != refused);
    testrun(0 == json_test_codec_free(refused));

    testrun(0 == codec);
    testrun(0 == g_plugin_bindings);
    testrun(0 == f->active_generators);
    testrun(2 == ref->refcount);
    testrun(refused_before + 2 == ov_codec_factory_refused_codecs());

    // The codec is gone now: its reference is given back by hand
    pthread_mutex_lock(&g_entries_lock);
    testrun(0 == release_dl_ref_locked(ref));
    pthread_mutex_unlock(&g_entries_lock);

    testrun(0 == ov_codec_factory_free(f));
    testrun(dls_before == open_dls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_codec_factory *factory_of_generator = 0;
static ov_codec_factory *other_factory_of_generator = 0;
static ov_codec_factory *result_of_free_in_generator = 0;
static bool global_free_in_generator_refused = false;

static ov_codec *codec_create_frees_own_factory(uint32_t ssid,
                                                const ov_value *parameters) {

    result_of_free_in_generator = ov_codec_factory_free(factory_of_generator);

    return mockup_codec_create_json(ssid, parameters);
}

static ov_codec *codec_create_gets_codec_of_other(uint32_t ssid,
                                                  const ov_value *parameters) {

    // the generator of the other factory frees the first one
    return ov_codec_factory_get_codec(other_factory_of_generator, "frees",
                                      ssid, parameters);
}

static ov_codec *codec_create_frees_global_factory(uint32_t ssid,
                                                   const ov_value *parameters) {

    global_free_in_generator_refused = (0 != ov_codec_factory_free(0));

    return mockup_codec_create_json(ssid, parameters);
}

/*----------------------------------------------------------------------------*/

static int test_free_within_own_generator_is_refused(void) {

    /* Who frees a factory waits for its generators. A generator which
     * freed its own factory waited for itself, forever: the free is
     * refused instead. */

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    testrun(0 == ov_codec_factory_install_codec(
                     f, "frees", codec_create_frees_own_factory));

    factory_of_generator = f;
    result_of_free_in_generator = 0;

    /* It is the end of the test instead of a test which never ends */
    alarm(20);

    ov_codec *codec = ov_codec_factory_get_codec(f, "frees", 1, 0);

    testrun(0 != codec);
    testrun(f == result_of_free_in_generator);
    testrun(0 == f->active_generators);
    // still a factory
    testrun(has_codec(f, "frees"));
    testrun(0 == ov_codec_free(codec));

    /* The generator of another factory, called by a generator of f */

    ov_codec_factory *outer = f;
    ov_codec_factory *inner = ov_codec_factory_create();
    testrun(0 != inner);

    testrun(0 == ov_codec_factory_install_codec(
                     outer, "nested", codec_create_gets_codec_of_other));
    testrun(0 == ov_codec_factory_install_codec(
                     inner, "frees", codec_create_frees_own_factory));

    other_factory_of_generator = inner;

    factory_of_generator = outer;
    result_of_free_in_generator = 0;

    codec = ov_codec_factory_get_codec(outer, "nested", 1, 0);

    testrun(0 != codec);
    testrun(outer == result_of_free_in_generator);
    testrun(has_codec(outer, "nested"));
    testrun(0 == outer->active_generators);
    testrun(0 == inner->active_generators);
    testrun(0 == ov_codec_free(codec));

    /* Outside of the generators the factories are freed as ever */

    testrun(0 == ov_codec_factory_free(inner));
    testrun(0 == ov_codec_factory_free(outer));

    /* The global factory */

    testrun(0 == ov_codec_factory_free(0));
    testrun(0 == ov_codec_factory_install_codec(
                     0, "frees_global", codec_create_frees_global_factory));

    global_free_in_generator_refused = false;

    codec = ov_codec_factory_get_codec(0, "frees_global", 1, 0);

    alarm(0);

    testrun(0 != codec);
    testrun(global_free_in_generator_refused);
    // it is still the global factory, with its codecs
    testrun(0 != g_factory);
    testrun(has_codec(g_factory, "frees_global"));
    testrun(0 == ov_codec_free(codec));

    testrun(0 == ov_codec_factory_free(0));
    testrun(0 == g_factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char const *id_of_hook_test_codec(void) { return "hook_test_codec"; }

static char const *id_none(void) { return 0; }

/*----------------------------------------------------------------------------*/

static int test_install_codec_hooks(void) {

    const size_t dls_before = open_dls;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    ov_result res = {0};

    // Shared object without the hook for the id
    testrun(!install_codec(f, 0, 0, mockup_codec_create_json, &res));
    testrun(OV_ERROR_CODE_NOT_IMPLEMENTED == res.error_code);
    testrun(0 != res.message);
    testrun(0 != strstr(res.message, OV_CODEC_ID_FUNCNAME));
    ov_result_clear(&res);

    // ... without the hook to create a codec
    testrun(!install_codec(f, 0, id_of_hook_test_codec, 0, &res));
    testrun(OV_ERROR_CODE_NOT_IMPLEMENTED == res.error_code);
    testrun(0 != res.message);
    testrun(0 != strstr(res.message, OV_CODEC_CREATE_FUNCNAME));
    ov_result_clear(&res);

    testrun(0 == find_entry(f, id_of_hook_test_codec()));

    // ... whose id hook does not yield an id
    testrun(!install_codec(f, 0, id_none, mockup_codec_create_json, &res));
    testrun(OV_ERROR_INTERNAL_SERVER == res.error_code);
    ov_result_clear(&res);

    testrun(0 == f->next);

    // No result wanted: Same outcome
    testrun(!install_codec(f, 0, 0, 0, 0));
    testrun(!install_codec(f, 0, id_none, mockup_codec_create_json, 0));
    testrun(0 == f->next);

    // Proper hooks
    testrun(install_codec(f, 0, id_of_hook_test_codec, mockup_codec_create_json,
                          &res));
    testrun(OV_ERROR_NOERROR == res.error_code);
    ov_result_clear(&res);

    codec_entry *entry = find_entry(f, id_of_hook_test_codec());
    testrun(0 != entry);
    testrun(mockup_codec_create_json == entry->next->get_codec_for);
    testrun(0 == entry->next->shared_object_handle);

    // No handle - no shared object
    testrun(!install_codec_from_handle(f, 0, &res));
    testrun(OV_ERROR_BAD_ARG == res.error_code);
    ov_result_clear(&res);

    dl_handle_ref no_handle = {.handle = 0, .refcount = 1};

    testrun(!install_codec_from_handle(f, &no_handle, &res));
    testrun(OV_ERROR_BAD_ARG == res.error_code);
    ov_result_clear(&res);
    testrun(1 == no_handle.refcount);

    testrun(0 == find_entry(f, "test_codec"));

    // Something which cannot be loaded leaves nothing open
    testrun(0 == open_dl_handle(0, 0));
    testrun(0 == open_dl_handle(OPENVOCS_ROOT "/build/test/ov_codec/plugins/"
                                              "there_is_no_such_plugin.so", 0));
    testrun(!ov_codec_factory_install_codec_from_so(
        f, OPENVOCS_ROOT "/build/test/ov_codec/plugins/there_is_no_such.so",
        &res));
    testrun(OV_ERROR_BAD_ARG == res.error_code);
    ov_result_clear(&res);
    testrun(dls_before == open_dls);

    f = ov_codec_factory_free(f);
    testrun(0 == f);
    testrun(dls_before == open_dls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool copy_file_with_mode(char const *from, char const *to,
                                mode_t mode) {

    // a former copy may be read only
    unlink(to);

    int in = open(from, O_RDONLY | O_CLOEXEC);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    bool ok = (0 <= in) && (0 <= out);

    char buf[4096];
    ssize_t got = 0;

    while (ok && (0 < (got = read(in, buf, sizeof(buf))))) {
        ok = (got == write(out, buf, (size_t)got));
    }

    ok = ok && (0 == got) && (0 == fchmod(out, mode));

    if (0 <= in) close(in);
    if (0 <= out) close(out);

    return ok;
}

/*----------------------------------------------------------------------------*/

static bool loads_and_closes(char const *path) {

    const size_t dls_before = open_dls;

    dl_handle_ref *ref = open_dl_handle(path, 0);

    if (0 == ref) {
        return false;
    }

    bool ok = (dls_before + 1 == open_dls) &&
              (0 != dlsym(ref->handle, OV_CODEC_ID_FUNCNAME));

    close_dl_handle(ref->handle);
    free(ref);

    return ok && (dls_before == open_dls);
}

/*----------------------------------------------------------------------------*/

static bool refused_because(ov_codec_factory *f, char const *path,
                            char const *reason) {

    ov_result res = {0};
    bool ok = !ov_codec_factory_install_codec_from_so(f, path, &res);
    char const *message = ov_result_get_message(res);
    ok = ok && (0 != message) && (0 != strstr(message, reason));
    if (!ok) {
        testrun_log("%s: %s", path, message ? message : "no reason");
    }
    ov_result_clear(&res);
    return ok;
}

#define TEST_PLUGIN_VERSION(n)                                                 \
    OPENVOCS_ROOT "/build/test/ov_codec/plugins_version/version_" n ".so"

/* A plugin tells the interface it was built for, and gets told why it is
 * refused */
static int test_plugin_version(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    const size_t dls_before = open_dls;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    ov_result res = {0};

    // of openvocs up to 4.7.0: without a version
    testrun(ov_codec_factory_install_codec_from_so(f, TEST_PLUGIN_SO, &res));
    testrun(OV_ERROR_NOERROR == res.error_code);
    ov_codec *codec = ov_codec_factory_get_codec(f, "test_codec", 1, 0);
    testrun(0 != codec);
    testrun(1 == ov_codec_get_channels(codec));
    testrun(0 == ov_codec_free(codec));

    // the one of this release
    testrun(1 == OV_CODEC_PLUGIN_VERSION);
    testrun(ov_codec_factory_install_codec_from_so(
        f, TEST_PLUGIN_VERSION("1"), &res));
    ov_result_clear(&res);
    codec = ov_codec_factory_get_codec(f, "test_codec", 1, 0);
    testrun(0 != codec);
    testrun(0 == ov_codec_free(codec));

    f = ov_codec_factory_free(f);
    testrun(0 == f);

    // another one
    f = ov_codec_factory_create();
    testrun(!ov_codec_factory_install_codec_from_so(
        f, TEST_PLUGIN_VERSION("9999"), &res));
    testrun(OV_ERROR_CODE_NOT_IMPLEMENTED == res.error_code);
    ov_result_clear(&res);
    testrun(refused_because(f, TEST_PLUGIN_VERSION("9999"), "9999"));
    testrun(!ov_codec_factory_install_codec_from_so(
        f, TEST_PLUGIN_VERSION("9999"), 0));
    testrun(0 == f->next);

    // the other reasons
    testrun(refused_because(f, 0, "no path"));
    testrun(refused_because(f, OPENVOCS_ROOT "/no_such_plugin.so",
                            "No such file"));
    testrun(refused_because(f, TEST_PLUGIN_DIR, "no regular file"));

    char dir[PATH_MAX] = {0};
    snprintf(dir, sizeof(dir), "%s",
             OPENVOCS_ROOT "/build/test/ov_codec/plugin_reasonXXXXXX");
    testrun(0 != mkdtemp(dir));
    char so[PATH_MAX] = {0};
    snprintf(so, sizeof(so), "%s/plugin.so", dir);

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0775));
    testrun(refused_because(f, so, "nobody else may write"));

    // no library: the reason of dlopen
    FILE *text = fopen(so, "w");
    testrun(0 != text);
    testrun(0 < fputs("no library\n", text));
    testrun(0 == fclose(text));
    testrun(0 == chmod(so, 0755));
    testrun(!ov_codec_factory_install_codec_from_so(f, so, &res));
    testrun(OV_ERROR_BAD_ARG == res.error_code);
    testrun(strlen(so) + 60 < strlen(ov_result_get_message(res)));
    testrun(0 == strstr(ov_result_get_message(res), "unknown reason"));
    ov_result_clear(&res);

    testrun(0 == unlink(so));
    testrun(0 == rmdir(dir));

    f = ov_codec_factory_free(f);
    testrun(0 == f);
    testrun(dls_before == open_dls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_plugin_file_is_trusted(void) {

    struct stat st = {.st_mode = S_IFREG | 0755, .st_uid = geteuid()};

    testrun(!plugin_file_is_trusted(0));
    testrun(plugin_file_is_trusted(&st));

    st.st_mode = S_IFREG | 0444;
    testrun(plugin_file_is_trusted(&st));

    st.st_mode = S_IFREG | 0775;
    testrun(!plugin_file_is_trusted(&st));

    st.st_mode = S_IFREG | 0757;
    testrun(!plugin_file_is_trusted(&st));

    st.st_mode = S_IFDIR | 0755;
    testrun(!plugin_file_is_trusted(&st));

    st.st_mode = S_IFREG | 0755;
    st.st_uid = 0;
    testrun(plugin_file_is_trusted(&st));

    // Owned by some other user
    st.st_uid = geteuid() + 1;
    if (0 == st.st_uid) st.st_uid = 2;
    testrun(!plugin_file_is_trusted(&st));

    SKIP_UNLESS_PLUGIN_LOADABLE();

    /* Files on disk: A copy of the test plugin with several modes. Kept in
     * the build tree, as /tmp may be mounted noexec, but not below
     * TEST_PLUGIN_DIR, which other tests load all plugins of. */
    char dir[PATH_MAX] = {0};
    snprintf(dir, sizeof(dir), "%s",
             OPENVOCS_ROOT "/build/test/ov_codec/plugin_modeXXXXXX");
    testrun(0 != mkdtemp(dir));

    char so[PATH_MAX] = {0};
    snprintf(so, sizeof(so), "%s/plugin.so", dir);

    const size_t dls_before = open_dls;

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0755));
    testrun(loads_and_closes(so));

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0500));
    testrun(loads_and_closes(so));

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0775));
    testrun(0 == open_dl_handle(so, 0));

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0757));
    testrun(0 == open_dl_handle(so, 0));

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0777));
    testrun(0 == open_dl_handle(so, 0));

#if defined(__APPLE__)

    // The mode does not show an ACL: neither of the file nor of its directory
    char command[PATH_MAX + 100] = {0};
    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0755));
    testrun(loads_and_closes(so));

    static const struct {
        char const *entry;
        bool loads;
    } acls[] = {
        {"everyone allow write", false},
        {"group:staff allow writesecurity", false},
        {"everyone allow read", true},
        {"everyone deny write", true},
        {"user:root allow write", true},
    };

    for (size_t i = 0; i < sizeof(acls) / sizeof(acls[0]); ++i) {
        snprintf(command, sizeof(command), "/bin/chmod +a '%s' '%s'",
                 acls[i].entry, so);
        testrun(0 == system(command));
        testrun(acls[i].loads == loads_and_closes(so));
        snprintf(command, sizeof(command), "/bin/chmod -N '%s'", so);
        testrun(0 == system(command));
    }

    snprintf(command, sizeof(command),
             "/bin/chmod +a 'everyone allow add_file' '%s'", dir);
    testrun(0 == system(command));
    testrun(!loads_and_closes(so));
    snprintf(command, sizeof(command), "/bin/chmod -N '%s'", dir);
    testrun(0 == system(command));
    testrun(loads_and_closes(so));

#endif

    // A directory is no plugin
    testrun(0 == open_dl_handle(dir, 0));

    /* Two files with the same content at once are two libraries - each
     * one named by a descriptor number of its own */
    char so_2[PATH_MAX] = {0};
    snprintf(so_2, sizeof(so_2), "%s/plugin_2.so", dir);

    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0755));
    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so_2, 0755));

    dl_handle_ref *ref = open_dl_handle(so, 0);
    dl_handle_ref *ref_2 = open_dl_handle(so_2, 0);
    testrun((0 != ref) && (0 != ref_2));
    testrun(ref->handle != ref_2->handle);
    testrun(dls_before + 2 == open_dls);

    close_dl_handle(ref->handle);
    close_dl_handle(ref_2->handle);
    free(ref);
    free(ref_2);
    testrun(0 == unlink(so_2));

    char name[64] = {0};
    char name_2[64] = {0};
    int fd = open(so, O_RDONLY | O_CLOEXEC);
    testrun(0 <= fd);

    const int named = unique_fd_name(fd, name, sizeof(name));

    if (0 == access("/proc/self/fd", F_OK)) {
        // never the same number again, though the first one is closed
        testrun(0 <= named);
        testrun(0 == close(named));
        const int named_2 = unique_fd_name(fd, name_2, sizeof(name_2));
        testrun(named < named_2);
        testrun(0 != strcmp(name, name_2));
        testrun(0 == close(named_2));
    } else {
        testrun(-1 == named);
    }

    testrun(0 == close(fd));

    testrun(dls_before == open_dls);

    testrun(0 == unlink(so));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_so_dir_loader(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    testrun(!is_shared_object(""));
    testrun(!is_shared_object("so"));
    testrun(!is_shared_object(".so"));
    testrun(!is_shared_object("codec.so.1"));
#if defined(__APPLE__)
    // a plugin built on macOS
    testrun(is_shared_object("codec.dylib"));
    testrun(is_shared_object("/some/where/codec.dylib"));
#else
    testrun(!is_shared_object("codec.dylib"));
#endif
    testrun(!is_shared_object(".dylib"));
    testrun(!is_shared_object("codec.dylib.1"));
    testrun(!is_shared_object("codec_so"));
    testrun(is_shared_object("a.so"));
    testrun(is_shared_object("/some/where/codec.so"));

    const size_t dls_before = open_dls;

    ov_codec_factory *f = ov_codec_factory_create();
    testrun(0 != f);

    so_dir_loader_args = (struct so_dir_loader_args_struct){
        .so_counter = 0,
        .factory = f,
    };

    // Only regular files are loaded - whatever their names look like
    testrun(0 == so_dir_loader(TEST_PLUGIN_SO, 0, FTW_D, 0));
    testrun(0 == so_dir_loader(TEST_PLUGIN_SO, 0, FTW_SL, 0));
    testrun(0 == so_dir_loader(TEST_PLUGIN_SO, 0, FTW_NS, 0));
    testrun(0 == so_dir_loader(0, 0, FTW_F, 0));
    // Only shared objects
    testrun(0 == so_dir_loader(TEST_PLUGIN_DIR, 0, FTW_F, 0));
    testrun(0 == so_dir_loader(TEST_PLUGIN_SO ".bak", 0, FTW_F, 0));
    // What cannot be loaded does not stop the walk, but does not count
    testrun(0 ==
            so_dir_loader(TEST_PLUGIN_DIR "no_such_plugin.so", 0, FTW_F, 0));

    testrun(0 == so_dir_loader_args.so_counter);
    testrun(0 == f->next);
    testrun(dls_before == open_dls);

    testrun(0 == so_dir_loader(TEST_PLUGIN_SO, 0, FTW_F, 0));

    testrun(1 == so_dir_loader_args.so_counter);
    testrun(0 != find_entry(f, "test_codec"));
    testrun(dls_before + 1 == open_dls);

    so_dir_loader_args.factory = 0;
    so_dir_loader_args.so_counter = 0;

    // A directory which is none
    ov_result res = {0};

    testrun(0 > ov_codec_factory_install_codec_from_so_dir(
                    f, TEST_PLUGIN_DIR "no/such/directory", &res));
    testrun(OV_ERROR_BAD_ARG == res.error_code);
    ov_result_clear(&res);

    testrun(0 > ov_codec_factory_install_codec_from_so_dir(f, 0, &res));
    testrun(OV_ERROR_BAD_ARG == res.error_code);
    ov_result_clear(&res);

    // The walker forgets the factory when done
    testrun(1 == ov_codec_factory_install_codec_from_so_dir(f, TEST_PLUGIN_DIR,
                                                            &res));
    testrun(0 == so_dir_loader_args.factory);
    ov_result_clear(&res);

    // Loaded twice: The first one was replaced and closed
    testrun(dls_before + 1 == open_dls);

    f = ov_codec_factory_free(f);
    testrun(0 == f);
    testrun(dls_before == open_dls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whether dir and each directory above it is owned by root or the effective
 * user and writable by nobody else: what the test expects of the place it
 * runs in, taken apart from the code under test */
static bool dir_chain_is_trusted(char const *dir) {

    char path[PATH_MAX] = {0};
    if ((0 == dir) || (0 == realpath(dir, path))) {
        return false;
    }

    for (;;) {

        struct stat st = {0};
        if ((0 != stat(path, &st)) ||
            (0 != (st.st_mode & (S_IWGRP | S_IWOTH))) ||
            ((0 != st.st_uid) && (geteuid() != st.st_uid))) {
            return false;
        }

        char *slash = strrchr(path, '/');
        if ((0 == slash) || (0 == strcmp(path, "/"))) {
            return true;
        }

        if (slash == path) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }
    }
}

/*----------------------------------------------------------------------------*/

static int test_plugin_dirs_are_trusted(void) {

    testrun(!plugin_dirs_are_trusted(0));
    testrun(!plugin_dirs_are_trusted("/no/such/plugin.so"));

    /* The positive cases need a tree nobody else may write to. CI runners
     * may not give one: the GitLab docker executor checks out and builds with
     * umask 0000, leaving the build tree writable by all. */
    const bool build_tree_trusted = dir_chain_is_trusted(TEST_PLUGIN_DIR);

    // the plugin of the tests, within the build tree of this user
    testrun(build_tree_trusted == plugin_dirs_are_trusted(TEST_PLUGIN_SO));

    char const *base = OPENVOCS_ROOT "/build/test/ov_codec";
    if (!build_tree_trusted) {
        base = getenv("HOME");
    }

    const bool base_trusted = build_tree_trusted || dir_chain_is_trusted(base);

    if (!base_trusted) {
        testrun_log("no directory found writable only by root or this user: "
                    "positive cases of plugin_dirs_are_trusted skipped");
        base = OPENVOCS_ROOT "/build/test/ov_codec";
    }

    // a directory others may write to
    char dir[PATH_MAX] = {0};
    testrun((int)sizeof(dir) >
            snprintf(dir, sizeof(dir), "%s/plugin_dirXXXXXX", base));
    testrun(0 != mkdtemp(dir));

    char so[PATH_MAX] = {0};
    snprintf(so, sizeof(so), "%s/plugin.so", dir);
    testrun(copy_file_with_mode(TEST_PLUGIN_SO, so, 0755));

    testrun(0 == chmod(dir, 0755));
    testrun(base_trusted == plugin_dirs_are_trusted(so));
    testrun(0 == chmod(dir, 0775));
    testrun(!plugin_dirs_are_trusted(so));
    testrun(0 == chmod(dir, 0757));
    testrun(!plugin_dirs_are_trusted(so));
    testrun(0 == chmod(dir, 0755));

    testrun(0 == unlink(so));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Without /proc the path without links is loaded, the one whose directories
 * were checked: a link in a directory others may write to is not followed
 * again by dlopen (it could be swapped after the check) */
static int test_plugin_loaded_by_resolved_path(void) {

    SKIP_UNLESS_PLUGIN_LOADABLE();

    char expected[PATH_MAX] = {0};
    testrun(0 != realpath(TEST_PLUGIN_SO, expected));

    char resolved[PATH_MAX] = {0};
    testrun(!plugin_path_resolve_trusted(0, resolved));
    testrun(!plugin_path_resolve_trusted(TEST_PLUGIN_SO, 0));

    // a link to the plugin, in a directory others may write to
    char dir[PATH_MAX] = {0};
    testrun((int)sizeof(dir) >
            snprintf(dir, sizeof(dir),
                     OPENVOCS_ROOT "/build/test/ov_codec/plugin_linkXXXXXX"));
    testrun(0 != mkdtemp(dir));
    testrun(0 == chmod(dir, 0777));

    char link[PATH_MAX] = {0};
    snprintf(link, sizeof(link), "%s/plugin.so", dir);
    testrun(0 == symlink(TEST_PLUGIN_SO, link));

    bool const trusted = plugin_path_resolve_trusted(link, resolved);
    testrun(trusted == plugin_dirs_are_trusted(TEST_PLUGIN_SO));

    // what is checked and loaded is the target, not the link
    testrun(0 == strcmp(expected, resolved));

    struct stat st = {0};
    testrun(0 == stat(TEST_PLUGIN_SO, &st));

    // the file checked: loaded
    void *handle = dlopen_checked_path(resolved, &st);
    testrun(0 != handle);
    testrun(0 == dlclose(handle));

    // another file than the one checked: not loaded
    struct stat other = st;
    other.st_ino += 1;
    testrun(0 == dlopen_checked_path(resolved, &other));

    // a link is no file of its own
    testrun(!same_file_at(link, &st));
    testrun(same_file_at(resolved, &st));

    // loaded by the link as well
    dl_handle_ref *ref = open_dl_handle(link, 0);
    testrun(0 != ref);
    pthread_mutex_lock(&g_entries_lock);
    handle = release_dl_ref_locked(ref);
    pthread_mutex_unlock(&g_entries_lock);
    testrun(0 != handle);
    close_dl_handle(handle);

    testrun(0 == unlink(link));
    testrun(0 == chmod(dir, 0755));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Once all numbers of descriptors were used to name plugins, one whose name
 * no library is loaded by is taken again (Linux: /proc only) */
static int test_unique_fd_name_reused(void) {

    if (0 != access("/proc/self/fd", F_OK)) {
        return testrun_log_skipped("needs /proc");
    }

    // (it belongs to another user, if the tests are run as root e.g.)
    SKIP_UNLESS_PLUGIN_LOADABLE();

    struct rlimit lim = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &lim));

    pthread_mutex_lock(&g_fd_name_lock);
    const int saved = g_fd_name_next;
    g_fd_name_next = (lim.rlim_cur > INT_MAX) ? INT_MAX : (int)lim.rlim_cur;
    pthread_mutex_unlock(&g_fd_name_lock);

    int fd = open(TEST_PLUGIN_SO, O_RDONLY | O_CLOEXEC);
    testrun(0 <= fd);

    char name[64] = {0};
    const int first = unique_fd_name(fd, name, sizeof(name));
    testrun(0 <= first);
    void *loaded = dlopen(name, RTLD_NOW);
    testrun(0 != loaded);
    close(first);

    // its name is not taken for another one while it is loaded
    for (size_t i = 0; i < 10; i++) {
        const int other = unique_fd_name(fd, name, sizeof(name));
        testrun(0 <= other);
        testrun(first != other);
        close(other);
    }

    // a plugin is loaded as often as wanted
    for (size_t i = 0; i < 50; i++) {
        dl_handle_ref *ref = open_dl_handle(TEST_PLUGIN_SO, 0);
        testrun(0 != ref);
        testrun(0 == close_dl_handle(release_dl_ref_locked(ref)));
    }

    dlclose(loaded);
    close(fd);

    pthread_mutex_lock(&g_fd_name_lock);
    g_fd_name_next = saved;
    pthread_mutex_unlock(&g_fd_name_lock);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_codec_factory", test_ov_codec_factory_create,
            test_ov_codec_factory_create_standard, test_ov_codec_factory_free,
            test_find_entry, test_ov_codec_factory_install_codec,
            test_ov_codec_factory_get_codec,
            test_ov_codec_factory_get_codec_from_value,
            test_ov_codec_factory_install_codec_from_so,
            test_ov_codec_factory_install_codec_from_so_dir,
            test_free_global_factory, test_g711_via_factory,
            test_failed_encode_changes_nothing,
            test_failed_decode_changes_nothing,
            test_replace_so_codec_in_use, test_concurrent_use,
            test_global_factory_teardown, test_release_dl_ref_locked,
            test_plugin_codec_free_trampoline, test_get_codec_failures,
            test_free_factory_with_many_shared_objects,
            test_free_waits_for_generators,
            test_free_waits_for_own_generators_only,
            test_get_codec_refusing_free,
            test_free_within_own_generator_is_refused, test_install_codec_hooks,
            test_plugin_version, test_plugin_file_is_trusted,
            test_so_dir_loader,
            test_unique_fd_name_reused, test_plugin_dirs_are_trusted,
            test_plugin_loaded_by_resolved_path);

/*----------------------------------------------------------------------------*/
