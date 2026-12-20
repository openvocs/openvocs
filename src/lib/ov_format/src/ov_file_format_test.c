/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_file_format_test.c
        @author         Markus Töpfer
        @author         Michael J. Beer

        @date           2021-01-02


        ------------------------------------------------------------------------
*/
#include "ov_file_format.c"
#include <ov_test/ov_test.h>

#include <ctype.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_time.h>

#include <pthread.h>

/*----------------------------------------------------------------------------*/

static bool handler_is_in_format_registry(ov_format_registry *registry,
                                          char const *type) {

    bool result = false;

    if (0 == type)
        return false;

    char const *test_string = "Geir nu garmr mjok fyr gnipahellir - festr man "
                              "slitna en freki renna";

    const size_t test_string_len = strlen(test_string) + 1;

    ov_format *dummy_bare =
        ov_format_from_memory((uint8_t *)test_string, test_string_len, OV_READ);

    if (0 == dummy_bare)
        return false;

    ov_format *type_fmt = ov_format_as(dummy_bare, type, 0, registry);

    if (0 != type_fmt) {

        result = true;
        type_fmt = ov_format_close(type_fmt);
        dummy_bare = 0;
    }

    if (0 != dummy_bare) {

        dummy_bare = ov_format_close(dummy_bare);
    }

    OV_ASSERT(0 == type_fmt);
    OV_ASSERT(0 == dummy_bare);

    return result;
}

/*----------------------------------------------------------------------------*/

static bool handlers_in_format_registry(ov_format_registry *registry,
                                        char const *const *types,
                                        const size_t num_types) {

    for (size_t i = 0; num_types > i; ++i) {

        if (!handler_is_in_format_registry(registry, types[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int check_parse_extensions(void) {

    ov_file_desc desc = {0};

    char *path = "/";
    testrun(!parse_extensions(NULL, NULL, 0));
    testrun(!parse_extensions(&desc, NULL, 0));
    testrun(!parse_extensions(NULL, path, 0));
    testrun(parse_extensions(&desc, path, 0));

    for (size_t i = 0; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    path = "/!";
    testrun(parse_extensions(&desc, path, 0));

    for (size_t i = 0; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    path = "x.y";
    testrun(parse_extensions(&desc, path, 0));
    testrun('y' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "y", 1));

    path = ".";
    testrun(parse_extensions(&desc, path, 0));

    for (size_t i = 0; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    path = "..";
    testrun(parse_extensions(&desc, path, 0));

    for (size_t i = 0; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    path = "x.y.z";
    testrun(parse_extensions(&desc, path, 0));
    testrun('z' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "z", 1));
    testrun('y' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "y", 1));

    path = "x.one.two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // do stop at 2 dots
    path = "x.one..three.four";
    testrun(parse_extensions(&desc, path, 0));

    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));

    for (size_t i = 1; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // do stop at 2 dots
    path = "..two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));

    for (size_t i = 2; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // do stop at 2 dots
    path = "/../two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));

    for (size_t i = 2; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // check we expect at least ONE char as filename
    path = ".one.two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun(0 == desc.ext[3][0]);

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // check we expect at least ONE char as filename
    // and do NOT validate the name!!!
    path = " .two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun(0 == desc.ext[3][0]);

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // check we parse dots only (and so support UTF8 unicode whatever)
    path = " .tw \ro.th\tree. four";
    testrun(parse_extensions(&desc, path, 0));
    testrun(' ' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], " four", 5));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "th\tree", 6));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "tw \ro", 5));
    testrun(0 == desc.ext[3][0]);

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    path = "../file.one.two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // . as first char will be ignored
    path = "./file.one.two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // ./ will be evaluated as extension ... (no stop defined)
    path = "/./file.one.two.three.four";
    testrun(parse_extensions(&desc, path, 0));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));
    testrun('/' == desc.ext[4][0]);
    testrun(0 == strncmp(desc.ext[4], "/file", 5));

    for (size_t i = 5; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // ./ will NOT be evaluated as extension ... (linux path as stop)
    path = "/./file.one.two.three.four";
    testrun(parse_extensions(&desc, path, '/'));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // .\ will NOT be evaluated as extension ... (windows path as stop)
    path = "\\.\\file.one.two.three.four";
    testrun(parse_extensions(&desc, path, 0x5C));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three", 5));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    // check to lower
    path = "file.oNe.Two.thRee112.FOUR";
    testrun(parse_extensions(&desc, path, '/'));
    testrun('f' == desc.ext[0][0]);
    testrun(0 == strncmp(desc.ext[0], "four", 4));
    testrun('t' == desc.ext[1][0]);
    testrun(0 == strncmp(desc.ext[1], "three112", 8));
    testrun('t' == desc.ext[2][0]);
    testrun(0 == strncmp(desc.ext[2], "two", 3));
    testrun('o' == desc.ext[3][0]);
    testrun(0 == strncmp(desc.ext[3], "one", 3));

    for (size_t i = 4; i < OV_FILE_EXT_MAX; i++) {
        for (size_t k = 0; k < OV_FILE_EXT_STRING_MAX; k++) {
            testrun(0 == desc.ext[i][k]);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_encoding_is_utf8(void) {

    char *file_ascii = ov_test_get_resource_path("ascii.file");
    char *file_utf8 = ov_test_get_resource_path("utf8.file");
    char *file_non_utf8 = ov_test_get_resource_path("non_utf8.file");

    unlink(file_ascii);
    unlink(file_utf8);
    unlink(file_non_utf8);

    size_t size = 100;
    uint8_t buf[size];
    memset(buf, 0, size);

    // write ascii file
    testrun(ov_random_bytes(buf, size));
    for (size_t i = 0; i < size; i++) {

        if (isascii(buf[i]))
            continue;

        buf[i] = 'A';
    }

    testrun(OV_FILE_SUCCESS == ov_file_write(file_ascii, buf, size, "w"));

    // write utf8 file
    uint8_t *buffer = buf;
    size_t len = size;
    // write at least 20 UTF8 chars
    testrun(ov_utf8_generate_random_buffer(&buffer, &len, 10));
    testrun(len < 96);
    // add some 4 byte UTF8 char, to ensure we do have some mulitbyte char
    buf[len + 1] = 0xF0; // Gothic Letter Ahsa U+10330
    buf[len + 2] = 0x90;
    buf[len + 3] = 0x8C;
    buf[len + 4] = 0xB0;

    testrun(OV_FILE_SUCCESS == ov_file_write(file_utf8, buf, size, "w"));

    // we have the valid UTF8 sequence in buf, so we make it invalid
    buf[len + 1] = 0xF0; // invalid 4 byte instead of Ahsa
    buf[len + 2] = 0xff;
    buf[len + 3] = 0x8C;
    buf[len + 4] = 0xB2;

    testrun(OV_FILE_SUCCESS == ov_file_write(file_non_utf8, buf, size, "w"));

    // test prep done

    testrun(!ov_file_encoding_is_utf8(NULL));

    // check path not file
    char *non_file_path = ov_test_get_resource_path(0);
    testrun(!ov_file_encoding_is_utf8(non_file_path));
    free(non_file_path);
    non_file_path = 0;

    // check file not found
    testrun(!ov_file_encoding_is_utf8("/not_exists_42431mfamsfaagggargagarsg"));

    testrun(ov_file_encoding_is_utf8(file_ascii));
    testrun(ov_file_encoding_is_utf8(file_utf8));
    testrun(!ov_file_encoding_is_utf8(file_non_utf8));

    unlink(file_ascii);
    unlink(file_utf8);
    unlink(file_non_utf8);

    free(file_ascii);
    free(file_utf8);
    free(file_non_utf8);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

static ov_buffer dummy_next_chunk(ov_format *f, size_t requested_bytes,
                                  void *data) {

    if (f || (0 == requested_bytes) || data) {
    };

    // this function does nothing but exists
    return (ov_buffer){0};
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_register(void) {

    ov_file_format_registry *reg = NULL;

    char const *ext[] = {"jpg", "jpeg", "JPG", "JPEG", "jPeg", "Jpg"};

    ov_file_format_parameter para =
        (ov_file_format_parameter){.name = "jpeg", .mime = "image/jpeg"};

    const ov_file_format_parameter *params = NULL;
    const ov_file_format_parameter *params2 = NULL;

    testrun(
        !ov_file_format_register(NULL, (ov_file_format_parameter){0}, 0, NULL));
    testrun(
        !ov_file_format_register(&reg, (ov_file_format_parameter){0}, 0, NULL));
    testrun(!ov_file_format_register(NULL, para, 0, NULL));

    testrun(NULL == reg);
    // create registry and set "jpeg"
    testrun(ov_file_format_register(&reg, para, 0, NULL));
    testrun(NULL != reg);
    // check registry created
    testrun(ov_file_format_registry_cast(reg));
    testrun(ov_dict_cast(reg->format));
    testrun(ov_dict_cast(reg->extensions));
    testrun(ov_dict_cast(reg->format_handler));
    testrun(1 == ov_dict_count(reg->format));
    testrun(0 == ov_dict_count(reg->extensions));

    testrun(handler_is_in_format_registry(reg->format_handler, para.name));

    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));

    testrun(0 == params->handler.create_data);
    testrun(0 == params->handler.free_data);
    testrun(0 == params->handler.next_chunk);
    testrun(0 == params->handler.write_chunk);

    testrun(params != &para);

    // check override
    ov_file_format_registry *backup = reg;
    testrun(ov_file_format_register(&reg, para, 0, NULL));
    testrun(NULL != reg);
    testrun(reg == backup);
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(0 == ov_dict_count(reg->extensions));

    testrun(handler_is_in_format_registry(reg->format_handler, para.name));

    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));

    testrun(0 == params->handler.create_data);
    testrun(0 == params->handler.free_data);
    testrun(0 == params->handler.next_chunk);
    testrun(0 == params->handler.write_chunk);

    testrun(params != &para);

    // check override with extensions
    testrun(ov_file_format_register(&reg, para, 1, ext));
    testrun(NULL != reg);
    testrun(reg == backup);
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(1 == ov_dict_count(reg->extensions));

    testrun(handler_is_in_format_registry(reg->format_handler, para.name));

    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);

    // the case of an extension is of no meaning
    char upper[50] = {0};
    for (size_t i = 0; ext[0][i] && (i + 1 < sizeof(upper)); i++)
        upper[i] = (char)toupper((unsigned char)ext[0][i]);
    testrun(params == ov_file_format_get_ext(reg, upper));

    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));

    // check override with multiple extensions
    testrun(ov_file_format_register(&reg, para, 2, ext));
    testrun(NULL != reg);
    testrun(reg == backup);
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(2 == ov_dict_count(reg->extensions));

    testrun(handler_is_in_format_registry(reg->format_handler, para.name));

    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);
    params2 = ov_file_format_get_ext(reg, ext[1]);
    testrun(params == params2);

    // check override with multiple extensions (case ignore)
    testrun(ov_file_format_register(&reg, para, 4, ext));
    testrun(NULL != reg);
    testrun(reg == backup);
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(2 == ov_dict_count(reg->extensions));
    testrun(handler_is_in_format_registry(reg->format_handler, para.name));
    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);
    params2 = ov_file_format_get_ext(reg, ext[1]);
    testrun(params == params2);

    // check override with multiple extensions (case ignore)
    testrun(ov_file_format_register(&reg, para, 6, ext));
    testrun(NULL != reg);
    testrun(reg == backup);
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(2 == ov_dict_count(reg->extensions));
    testrun(handler_is_in_format_registry(reg->format_handler, para.name));
    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);
    params2 = ov_file_format_get_ext(reg, ext[1]);
    testrun(params == params2);

    para.handler = (ov_format_handler){.next_chunk = dummy_next_chunk};

    // override with some actual ov_format handler
    testrun(ov_file_format_register(&reg, para, 6, ext));
    testrun(NULL != reg);
    testrun(reg == backup);
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(2 == ov_dict_count(reg->extensions));
    testrun(handler_is_in_format_registry(reg->format_handler, para.name));
    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);
    params2 = ov_file_format_get_ext(reg, ext[1]);
    testrun(params == params2);

    // try to overide with handler set
    testrun(ov_file_format_register(&reg, para, 6, ext));
    // check content
    testrun(1 == ov_dict_count(reg->format));
    testrun(2 == ov_dict_count(reg->extensions));

    testrun(handler_is_in_format_registry(reg->format_handler, para.name));

    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);
    params2 = ov_file_format_get_ext(reg, ext[1]);
    testrun(params == params2);

    // set extensions to different name
    strcpy(para.name, "no jpeg");
    testrun(ov_file_format_register(&reg, para, 6, ext));
    // check content
    testrun(2 == ov_dict_count(reg->format));
    testrun(2 == ov_dict_count(reg->extensions));

    char const *format_types_present[] = {"jpeg", "no jpeg"};

    testrun(handlers_in_format_registry(reg->format_handler,
                                        format_types_present, 2));

    params = ov_file_format_get(reg, para.name);
    testrun(params);
    testrun(0 == strcmp(params->name, para.name));
    testrun(0 == strcmp(params->mime, para.mime));
    params2 = ov_file_format_get_ext(reg, ext[0]);
    testrun(params == params2);
    params2 = ov_file_format_get_ext(reg, ext[1]);
    testrun(params == params2);
    params = ov_file_format_get(reg, "jpeg");
    testrun(params);
    testrun(params != params2);

    testrun(ov_file_format_free_registry(&reg));
    testrun(NULL == reg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_free_registry(void) {

    ov_file_format_registry *reg = NULL;

    char const *ext[] = {"jpg", "jpeg", "JPG", "JPEG", "jPeg", "Jpg"};

    ov_file_format_parameter para =
        (ov_file_format_parameter){.name = "jpeg", .mime = "image/jpeg"};

    testrun(NULL == reg);
    // create registry and set "jpeg"
    testrun(ov_file_format_register(&reg, para, 6, ext));

    testrun(ov_file_format_free_registry(NULL));
    testrun(reg);
    testrun(ov_file_format_free_registry(&reg));
    testrun(reg == NULL);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_desc_from_path(void) {

    size_t size = 100;
    uint8_t buf[size];
    memset(buf, 0, size);
    testrun(ov_random_bytes(buf, size));

    size_t min = 10;

    char *files[] = {ov_test_get_resource_path("file.1"),
                     ov_test_get_resource_path("file.2"),
                     ov_test_get_resource_path("file.x.y"),
                     ov_test_get_resource_path("file.a.b.c.d"),
                     ov_test_get_resource_path("file.json.zip.1"),
                     ov_test_get_resource_path("file.jG.WHAT1.eVer")};

    size_t items = sizeof(files) / sizeof(files[0]);

    for (size_t i = 0; i < items; i++) {

        unlink(files[i]);
        testrun(OV_FILE_SUCCESS == ov_file_write(files[i], buf, min + i, "w"));
    }

    ov_file_desc desc[items];
    memset(desc, 0, items * sizeof(ov_file_desc));

    for (size_t i = 0; i < items; i++) {

        desc[i] = ov_file_desc_from_path(files[i]);
        testrun(desc[i].bytes == (ssize_t)(min + i));
    }

    // check extensions parsed
    testrun(0 != desc[0].ext[0][0]);
    testrun(0 == desc[0].ext[1][0]);
    testrun(0 == memcmp(desc[0].ext[0], "1", 1));

    testrun(0 != desc[1].ext[0][0]);
    testrun(0 == desc[1].ext[1][0]);
    testrun(0 == memcmp(desc[1].ext[0], "2", 1));

    testrun(0 != desc[2].ext[0][0]);
    testrun(0 != desc[2].ext[1][0]);
    testrun(0 == desc[2].ext[2][0]);
    testrun(0 == memcmp(desc[2].ext[0], "y", 1));
    testrun(0 == memcmp(desc[2].ext[1], "x", 1));

    testrun(0 != desc[3].ext[0][0]);
    testrun(0 != desc[3].ext[1][0]);
    testrun(0 != desc[3].ext[2][0]);
    testrun(0 != desc[3].ext[3][0]);
    testrun(0 == desc[3].ext[4][0]);
    testrun(0 == memcmp(desc[3].ext[0], "d", 1));
    testrun(0 == memcmp(desc[3].ext[1], "c", 1));
    testrun(0 == memcmp(desc[3].ext[2], "b", 1));
    testrun(0 == memcmp(desc[3].ext[3], "a", 1));

    testrun(0 != desc[4].ext[0][0]);
    testrun(0 != desc[4].ext[1][0]);
    testrun(0 != desc[4].ext[2][0]);
    testrun(0 == desc[4].ext[3][0]);
    testrun(0 == memcmp(desc[4].ext[2], "json", 4));
    testrun(0 == memcmp(desc[4].ext[1], "zip", 3));
    testrun(0 == memcmp(desc[4].ext[0], "1", 1));

    // check to parse to small letters
    testrun(0 != desc[5].ext[0][0]);
    testrun(0 != desc[5].ext[1][0]);
    testrun(0 != desc[5].ext[2][0]);
    testrun(0 == desc[5].ext[3][0]);
    testrun(0 == memcmp(desc[5].ext[2], "jg", 2));
    testrun(0 == memcmp(desc[5].ext[1], "what1", 5));
    testrun(0 == memcmp(desc[5].ext[0], "ever", 4));

    char *non_file_path = ov_test_get_resource_path(0);
    ov_file_desc x = ov_file_desc_from_path(non_file_path);
    free(non_file_path);
    non_file_path = 0;
    testrun(-1 == x.bytes);

    x = ov_file_desc_from_path("/dgafsfsdffwer2r3433qewa234/"
                               "not_exists_42431mfamsfaagggargagarsg");
    testrun(-1 == x.bytes);

    for (size_t i = 0; i < items; i++) {
        unlink(files[i]);
        free(files[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_get_desc(void) {

    size_t size = 100;
    uint8_t buf[size];
    memset(buf, 0, size);
    testrun(ov_random_bytes(buf, size));

    ssize_t min = 10;

    char *files[] = {ov_test_get_resource_path("file.a"),
                     ov_test_get_resource_path("file.b"),
                     ov_test_get_resource_path("file.a.b"),
                     ov_test_get_resource_path("file.a.b.c")};

    size_t items = sizeof(files) / sizeof(files[0]);

    for (size_t i = 0; i < items; i++) {

        unlink(files[i]);
        testrun(OV_FILE_SUCCESS == ov_file_write(files[i], buf, min, "w"));
    }

    ov_file_format_registry *reg = NULL;

    char const *ext_b[] = {"b"};
    ov_file_format_parameter para_b = (ov_file_format_parameter){

        .name = "b", .mime = "b_mime"};

    char const *ext_c[] = {"c"};
    ov_file_format_parameter para_c = (ov_file_format_parameter){

        .name = "c", .mime = "c_mime"};

    testrun(ov_file_format_register(&reg, para_b, 1, ext_b));
    testrun(reg);

    ov_file_format_desc format = ov_file_format_get_desc(NULL, NULL);
    testrun(-1 == format.desc.bytes);
    format = ov_file_format_get_desc(reg, NULL);
    testrun(-1 == format.desc.bytes);

    // work without some registry for mime data
    format = ov_file_format_get_desc(NULL, files[0]);
    testrun(-1 != format.desc.bytes);
    testrun(min == format.desc.bytes);
    testrun(0 != format.desc.ext[0][0]);
    testrun(0 == format.desc.ext[1][0]);
    testrun(0 == memcmp(format.desc.ext[0], "a", 1));
    testrun(0 == format.mime[0]);

    // mime type not enabled
    format = ov_file_format_get_desc(reg, files[0]);
    testrun(min == format.desc.bytes);
    testrun(0 != format.desc.ext[0][0]);
    testrun(0 == format.desc.ext[1][0]);
    testrun(0 == memcmp(format.desc.ext[0], "a", 1));
    testrun(0 == format.mime[0]);

    // mime type enabled
    format = ov_file_format_get_desc(reg, files[1]);
    testrun(min == format.desc.bytes);
    testrun(0 != format.desc.ext[0][0]);
    testrun(0 == format.desc.ext[1][0]);
    testrun(0 == memcmp(format.desc.ext[0], "b", 1));
    testrun(0 == strcmp(format.mime, "b_mime"));

    // mime type not enabled
    format = ov_file_format_get_desc(reg, files[3]);
    testrun(min == format.desc.bytes);
    testrun(0 != format.desc.ext[0][0]);
    testrun(0 != format.desc.ext[1][0]);
    testrun(0 != format.desc.ext[2][0]);
    testrun(0 == format.desc.ext[3][0]);
    testrun(0 == memcmp(format.desc.ext[0], "c", 1));
    testrun(0 == format.mime[0]);

    testrun(ov_file_format_register(&reg, para_c, 1, ext_c));

    // mime type enabled
    format = ov_file_format_get_desc(reg, files[3]);
    testrun(min == format.desc.bytes);
    testrun(0 != format.desc.ext[0][0]);
    testrun(0 != format.desc.ext[1][0]);
    testrun(0 != format.desc.ext[2][0]);
    testrun(0 == format.desc.ext[3][0]);
    testrun(0 == memcmp(format.desc.ext[0], "c", 1));
    testrun(0 == strcmp(format.mime, "c_mime"));

    // mime type of last ext applied
    format = ov_file_format_get_desc(reg, files[3]);
    testrun(min == format.desc.bytes);
    testrun(0 != format.desc.ext[0][0]);
    testrun(0 != format.desc.ext[1][0]);
    testrun(0 != format.desc.ext[2][0]);
    testrun(0 == format.desc.ext[3][0]);
    testrun(0 == memcmp(format.desc.ext[0], "c", 1));
    testrun(0 == memcmp(format.desc.ext[1], "b", 1));
    testrun(0 == memcmp(format.desc.ext[2], "a", 1));
    testrun(0 == strcmp(format.mime, "c_mime"));

    testrun(ov_file_format_free_registry(&reg));

    for (size_t i = 0; i < items; i++) {
        unlink(files[i]);
        free(files[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_get(void) {

    ov_file_format_registry *reg = NULL;

    char const *ext[][1] = {"a", "b", "c"};

    ov_file_format_parameter para[] = {
        (ov_file_format_parameter){.name = "a", .mime = "a_mime"},
        (ov_file_format_parameter){.name = "b", .mime = "b_mime"},
        (ov_file_format_parameter){.name = "c", .mime = "c_mime"}};

    for (size_t i = 0; i < 3; i++) {
        testrun(ov_file_format_register(&reg, para[i], 1, ext[i]));
    }

    testrun(reg);

    testrun(!ov_file_format_get(NULL, NULL));
    testrun(!ov_file_format_get(reg, NULL));
    testrun(!ov_file_format_get(NULL, "a"));

    for (size_t i = 0; i < 3; i++) {
        testrun(ov_file_format_get(reg, para[i].name));
    }

    testrun(!ov_file_format_get(reg, "d"));

    testrun(ov_file_format_free_registry(&reg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_get_ext(void) {

    ov_file_format_registry *reg = NULL;

    char const *ext[][1] = {"a", "b", "c"};

    ov_file_format_parameter para[] = {
        (ov_file_format_parameter){.name = "a", .mime = "a_mime"},
        (ov_file_format_parameter){.name = "b", .mime = "b_mime"},
        (ov_file_format_parameter){.name = "c", .mime = "c_mime"}};

    for (size_t i = 0; i < 3; i++) {
        testrun(ov_file_format_register(&reg, para[i], 1, ext[i]));
    }

    testrun(reg);

    testrun(!ov_file_format_get_ext(NULL, NULL));
    testrun(!ov_file_format_get_ext(reg, NULL));
    testrun(!ov_file_format_get_ext(NULL, "a"));

    for (size_t i = 0; i < 3; i++) {
        testrun(ov_file_format_get_ext(reg, ext[i][0]));
    }

    testrun(!ov_file_format_get_ext(reg, "d"));

    testrun(ov_file_format_free_registry(&reg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct container {

    uint64_t stop_time;
    ov_file_format_registry *registry;

    ssize_t bytes;
    char *files[4];
    char *mime[4];
};

/*----------------------------------------------------------------------------*/

static void *thread_test_get_desc(void *arg) {

    if (!arg)
        goto error;

    //    pthread_t id = pthread_self();

    struct container *container = (struct container *)arg;

    uint64_t current = ov_time_get_current_time_usecs();
    uint32_t random = 0;

    while (current < container->stop_time) {

        random = ov_random_uint32() % 4;

        ov_file_format_desc format = ov_file_format_get_desc(
            container->registry, container->files[random]);
        /*
                fprintf(
                    stdout, "%li - %i|%s\n", (long)id, random,
           container->files[random]);
        */
        OV_ASSERT(format.desc.bytes == container->bytes);
        OV_ASSERT(0 == strcmp(format.mime, container->mime[random]));

        /* We do not perform the ext check here */

        current = ov_time_get_current_time_usecs();
    }

error:
    // NOTE using pthread_exit creates some valgrind unclean state,
    // as processing within the thread is done anyway, we just return here
    return NULL;
}

/*----------------------------------------------------------------------------*/

int check_parallel_requests(void) {

    /*
     *  This test is to verify threadsafe use of ov_file_format_get_desc
     *
     *  In principle we just spawn some threads and let the function
     *  execute in each thread.
     *
     *  This will check parallel file read over ov_file_desc_from_path,
     *  as well as parallel access of the extension dict of the registry.
     */

    size_t size = 100;
    uint8_t buf[size];
    memset(buf, 0, size);
    testrun(ov_random_bytes(buf, size));

    ssize_t min = 10;

    struct container container = (struct container){

        .files = {ov_test_get_resource_path("file.a"),
                  ov_test_get_resource_path("file.b"),
                  ov_test_get_resource_path("file.a.b"),
                  ov_test_get_resource_path("file.a.b.c")},

        .mime = {"a_mime", "b_mime", "b_mime", "c_mime"},

        .bytes = min,

    };

    char const *ext[][1] = {"a", "b", "c"};

    for (size_t i = 0; i < 4; i++) {

        unlink(container.files[i]);
        testrun(OV_FILE_SUCCESS ==
                ov_file_write(container.files[i], buf, min, "w"));
    }

    ov_file_format_registry *reg = NULL;

    testrun(ov_file_format_register(&reg,
                                    (ov_file_format_parameter){
                                        .name = "a",
                                        .mime = "a_mime",
                                    },
                                    1, ext[0]));

    testrun(ov_file_format_register(&reg,
                                    (ov_file_format_parameter){
                                        .name = "b",
                                        .mime = "b_mime",
                                    },
                                    1, ext[1]));

    testrun(ov_file_format_register(&reg,
                                    (ov_file_format_parameter){
                                        .name = "c",
                                        .mime = "c_mime",
                                    },
                                    1, ext[2]));

    /* <-- env prepared */

    uint64_t testtime = 5 * 1000 * 1000;

    container.registry = reg;
    container.stop_time = ov_time_get_current_time_usecs() + testtime;

    pthread_t threads[10] = {0};

    for (size_t i = 0; i < 10; i++) {

        testrun(0 == pthread_create(&threads[i], NULL, thread_test_get_desc,
                                    &container));
    }

    for (size_t i = 0; i < 10; i++) {

        testrun(0 == pthread_join(threads[i], NULL));
    }

    /* cleanup --> */

    testrun(ov_file_format_free_registry(&reg));

    for (size_t i = 0; i < 4; i++) {
        unlink(container.files[i]);
        free(container.files[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_register_values_to_value(void) {

    ov_value *out = NULL;
    ov_value *arr = NULL;

    testrun(!ov_file_format_register_values_to_value(
        (ov_file_format_parameter){0}, 0, NULL));

    testrun(!ov_file_format_register_values_to_value(
        (ov_file_format_parameter){0}, 0, NULL));

    testrun(!ov_file_format_register_values_to_value(
        (ov_file_format_parameter){0}, 1, NULL));

    testrun(!ov_file_format_register_values_to_value(
        (ov_file_format_parameter){0}, 0, (char const *[]){"1"}));

    // check min vaid input
    out = ov_file_format_register_values_to_value((ov_file_format_parameter){0},
                                                 1, (char const *[]){"1"});

    testrun(out);
    testrun(1 == ov_value_object_count(out));
    arr = ov_value_object_get(out, OV_KEY_EXTENSION);
    testrun(1 == ov_value_array_count(arr));
    testrun(
        0 == strcmp("1", ov_value_get_string(ov_value_array_get(arr, 0))));
    out = ov_value_free(out);

    out = ov_file_format_register_values_to_value(
        (ov_file_format_parameter){0}, 3, (char const *[]){"1", "2", "3"});

    testrun(out);
    testrun(1 == ov_value_object_count(out));
    arr = ov_value_object_get(out, OV_KEY_EXTENSION);
    testrun(3 == ov_value_array_count(arr));
    testrun(
        0 == strcmp("1", ov_value_get_string(ov_value_array_get(arr, 0))));
    testrun(0 == strcmp("2", ov_value_get_string(ov_value_array_get(arr, 1))));
    testrun(0 == strcmp("3", ov_value_get_string(ov_value_array_get(arr, 2))));
    out = ov_value_free(out);

    out = ov_file_format_register_values_to_value(
        (ov_file_format_parameter){.name = "name", .mime = "mime"}, 3,
        (char const *[]){"1", "2", "3"});

    testrun(out);
    testrun(2 == ov_value_object_count(out));
    testrun(0 == strcmp("mime", ov_value_get_string(
                                    ov_value_object_get(out, OV_KEY_MIME))));
    arr = ov_value_object_get(out, OV_KEY_EXTENSION);
    testrun(3 == ov_value_array_count(arr));
    testrun(
        0 == strcmp("1", ov_value_get_string(ov_value_array_get(arr, 0))));
    testrun(0 == strcmp("2", ov_value_get_string(ov_value_array_get(arr, 1))));
    testrun(0 == strcmp("3", ov_value_get_string(ov_value_array_get(arr, 2))));
    out = ov_value_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_register_values_from_value(void) {

    ov_value *val = NULL;
    ov_value *arr = NULL;

    val = ov_file_format_register_values_to_value(
        (ov_file_format_parameter){.name = "name", .mime = "mime"}, 3,
        (char const *[]){"1", "2", "3"});

    testrun(val);
    testrun(2 == ov_value_object_count(val));
    testrun(0 == strcmp("mime", ov_value_get_string(
                                    ov_value_object_get(val, OV_KEY_MIME))));
    arr = ov_value_object_get(val, OV_KEY_EXTENSION);
    testrun(3 == ov_value_array_count(arr));
    testrun(
        0 == strcmp("1", ov_value_get_string(ov_value_array_get(arr, 0))));
    testrun(0 == strcmp("2", ov_value_get_string(ov_value_array_get(arr, 1))));
    testrun(0 == strcmp("3", ov_value_get_string(ov_value_array_get(arr, 2))));

    ov_file_format_parameter para = {0};
    size_t size = OV_FILE_EXT_MAX;
    size_t p_size = size;
    char *array[OV_FILE_EXT_MAX];
    memset(array, 0, sizeof(array));

    testrun(!ov_file_format_register_values_from_value(NULL, NULL, NULL, NULL,
                                                      NULL));
    testrun(!ov_file_format_register_values_from_value(NULL, NULL, &para,
                                                      &p_size, array));
    testrun(!ov_file_format_register_values_from_value(val, NULL, NULL, &p_size,
                                                      array));
    testrun(!ov_file_format_register_values_from_value(val, NULL, &para, NULL,
                                                      array));
    testrun(!ov_file_format_register_values_from_value(val, NULL, &para, &p_size,
                                                      NULL));

    testrun(ov_file_format_register_values_from_value(val, NULL, &para, &p_size,
                                                     array));
    testrun(p_size == 3);
    testrun(0 == strcmp(array[0], "1"));
    testrun(0 == strcmp(array[1], "2"));
    testrun(0 == strcmp(array[2], "3"));
    testrun(0 == strcmp(para.mime, "mime"));
    testrun(0 == para.name[0]);

    p_size = size;
    testrun(ov_file_format_register_values_from_value(val, "x", &para, &p_size,
                                                     array));
    testrun(p_size == 3);
    testrun(0 == strcmp(array[0], "1"));
    testrun(0 == strcmp(array[1], "2"));
    testrun(0 == strcmp(array[2], "3"));
    testrun(0 == strcmp(para.mime, "mime"));
    testrun(0 == strcmp(para.name, "x"));

    p_size = 1;
    testrun(!ov_file_format_register_values_from_value(val, "x", &para, &p_size,
                                                      array));
    p_size = 2;
    testrun(!ov_file_format_register_values_from_value(val, "x", &para, &p_size,
                                                      array));
    p_size = 3;
    testrun(ov_file_format_register_values_from_value(val, "new", &para, &p_size,
                                                     array));
    testrun(p_size == 3);
    testrun(0 == strcmp(array[0], "1"));
    testrun(0 == strcmp(array[1], "2"));
    testrun(0 == strcmp(array[2], "3"));
    testrun(0 == strcmp(para.mime, "mime"));
    testrun(0 == strcmp(para.name, "new"));

    // check as integrated object
    ov_value *obj = ov_value_object();
    testrun(ov_value_object_set(obj, "name", val));
    p_size = size;
    testrun(!ov_file_format_register_values_from_value(obj, "other_name", &para,
                                                      &p_size, array));
    testrun(ov_file_format_register_values_from_value(obj, "name", &para,
                                                     &p_size, array));
    testrun(p_size == 3);
    testrun(0 == strcmp(array[0], "1"));
    testrun(0 == strcmp(array[1], "2"));
    testrun(0 == strcmp(array[2], "3"));
    testrun(0 == strcmp(para.mime, "mime"));
    testrun(0 == strcmp(para.name, "name"));

    // check without mime
    testrun(ov_value_object_del(val, OV_KEY_MIME));
    testrun(!ov_file_format_register_values_from_value(val, "name", &para,
                                                      &p_size, array));
    testrun(!ov_file_format_register_values_from_value(obj, "name", &para,
                                                      &p_size, array));

    ov_value *mime = ov_value_string("image/jpeg");
    testrun(ov_value_object_set(val, OV_KEY_MIME, mime));
    testrun(ov_file_format_register_values_from_value(obj, "name", &para,
                                                     &p_size, array));
    testrun(p_size == 3);
    testrun(0 == strcmp(array[0], "1"));
    testrun(0 == strcmp(array[1], "2"));
    testrun(0 == strcmp(array[2], "3"));
    testrun(0 == strcmp(para.mime, "image/jpeg"));
    testrun(0 == strcmp(para.name, "name"));

    memset(array, 0, sizeof(array));
    testrun(ov_value_clear(ov_value_object_get(val, OV_KEY_EXTENSION)));
    testrun(0 ==
            ov_value_array_count(ov_value_object_get(val, OV_KEY_EXTENSION)));

    testrun(ov_file_format_register_values_from_value(obj, "name", &para,
                                                     &p_size, array));
    testrun(p_size == 0);
    testrun(0 == (array[0]));
    testrun(0 == (array[1]));
    testrun(0 == (array[2]));
    testrun(0 == strcmp(para.mime, "image/jpeg"));
    testrun(0 == strcmp(para.name, "name"));

    obj = ov_value_free(obj);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_register_from_json_from_path(void) {

    char *dir = ov_test_get_resource_path("mime");

    char *files[] = {ov_test_get_resource_path("mime/ogg.json"),
                     ov_test_get_resource_path("mime/jpeg.json"),
                     ov_test_get_resource_path("mime/html.json"),
                     ov_test_get_resource_path("mime/bmp.mime"),
                     ov_test_get_resource_path("mime/png.mime"),
                     ov_test_get_resource_path("mime/pdf"),
                     ov_test_get_resource_path("mime/truetype"),
                     ov_test_get_resource_path("mime/invalid.json")};

    size_t items = sizeof(files) / sizeof(files[0]);

    for (size_t i = 0; i < items; i++) {

        unlink(files[i]);
    }

    rmdir(dir);
    testrun(0 == mkdir(dir, 0700));

    char *content[] = {

        "{"
        "\"ogg audio\":{"
        "\"mime\": \"audio/ogg\","
        "\"extension\":["
        "\"ogg\","
        "\"oga\""
        "]"
        "},"
        "\"ogg video\":{"
        "\"mime\": \"video/ogg\","
        "\"extension\":["
        "\"ogv\""
        "]"
        "},"
        "\"ogg app\":{"
        "\"mime\": \"application/ogg\","
        "\"extension\":["
        "\"ogx\""
        "]"
        "}"
        "}",

        "{"
        "\"jpeg\":{"
        "\"mime\": \"image/jpeg\","
        "\"extension\":["
        "\"jpg\","
        "\"jpeg\""
        "]"
        "}"
        "}",

        "{"
        "\"html\":{"
        "\"mime\": \"text/html\","
        "\"extension\":["
        "\"htm\","
        "\"html\""
        "]"
        "}"
        "}",

        "{"
        "\"bmp\":{"
        "\"mime\": \"image/bmp\","
        "\"extension\":["
        "\"bmp\""
        "]"
        "}"
        "}",

        "{"
        "\"png\":{"
        "\"mime\": \"image/png\","
        "\"extension\":["
        "\"png\""
        "]"
        "}"
        "}",

        "{"
        "\"pdf\":{"
        "\"mime\": \"application/pdf\","
        "\"extension\":["
        "\"pdf\""
        "]"
        "}"
        "}",

        "{"
        "\"truetype\":{"
        "\"mime\": \"font/ttf\","
        "\"extension\":["
        "\"ttf\""
        "]"
        "}"
        "}",

        "{"
        "\"invalid\":null"
        "}"

    };

    // we do not write the invalid file yet
    for (size_t i = 0; i < items - 1; i++) {

        testrun(OV_FILE_SUCCESS == ov_file_write(files[i],
                                                 (uint8_t *)content[i],
                                                 strlen(content[i]), "w"));
    }

    ov_file_format_registry *reg = NULL;

    testrun(!ov_file_format_register_from_json_from_path(NULL, NULL, NULL));
    testrun(!ov_file_format_register_from_json_from_path(&reg, NULL, NULL));
    testrun(!ov_file_format_register_from_json_from_path(NULL, dir, NULL));

    // load all files from dir (NOTE invalid not written yet!)
    testrun(ov_file_format_register_from_json_from_path(&reg, dir, NULL));
    // check registry
    testrun(ov_file_format_get(reg, "ogg audio"));
    testrun(ov_file_format_get(reg, "ogg video"));
    testrun(ov_file_format_get(reg, "ogg app"));
    testrun(ov_file_format_get(reg, "jpeg"));
    testrun(ov_file_format_get(reg, "html"));
    testrun(ov_file_format_get(reg, "bmp"));
    testrun(ov_file_format_get(reg, "png"));
    testrun(ov_file_format_get(reg, "pdf"));
    testrun(ov_file_format_get(reg, "truetype"));
    testrun(ov_file_format_free_registry(&reg));

    // load all json extensions
    testrun(ov_file_format_register_from_json_from_path(&reg, dir, "json"));
    // check registry
    testrun(ov_file_format_get(reg, "ogg audio"));
    testrun(ov_file_format_get(reg, "ogg video"));
    testrun(ov_file_format_get(reg, "ogg app"));
    testrun(ov_file_format_get(reg, "jpeg"));
    testrun(ov_file_format_get(reg, "html"));
    testrun(!ov_file_format_get(reg, "bmp"));
    testrun(!ov_file_format_get(reg, "png"));
    testrun(!ov_file_format_get(reg, "pdf"));
    testrun(!ov_file_format_get(reg, "truetype"));
    testrun(ov_file_format_free_registry(&reg));

    // load all mime extensions
    testrun(ov_file_format_register_from_json_from_path(&reg, dir, "mime"));
    // check registry
    testrun(!ov_file_format_get(reg, "ogg audio"));
    testrun(!ov_file_format_get(reg, "ogg video"));
    testrun(!ov_file_format_get(reg, "ogg app"));
    testrun(!ov_file_format_get(reg, "jpeg"));
    testrun(!ov_file_format_get(reg, "html"));
    testrun(ov_file_format_get(reg, "bmp"));
    testrun(ov_file_format_get(reg, "png"));
    testrun(!ov_file_format_get(reg, "pdf"));
    testrun(!ov_file_format_get(reg, "truetype"));

    // load additonal json extensions
    testrun(ov_file_format_register_from_json_from_path(&reg, dir, "json"));
    // check registry
    testrun(ov_file_format_get(reg, "ogg audio"));
    testrun(ov_file_format_get(reg, "ogg video"));
    testrun(ov_file_format_get(reg, "ogg app"));
    testrun(ov_file_format_get(reg, "jpeg"));
    testrun(ov_file_format_get(reg, "html"));
    testrun(ov_file_format_get(reg, "bmp"));
    testrun(ov_file_format_get(reg, "png"));
    testrun(!ov_file_format_get(reg, "pdf"));
    testrun(!ov_file_format_get(reg, "truetype"));

    // reload all (override mode)
    testrun(ov_file_format_register_from_json_from_path(&reg, dir, NULL));
    // check registry
    testrun(ov_file_format_get(reg, "ogg audio"));
    testrun(ov_file_format_get(reg, "ogg video"));
    testrun(ov_file_format_get(reg, "ogg app"));
    testrun(ov_file_format_get(reg, "jpeg"));
    testrun(ov_file_format_get(reg, "html"));
    testrun(ov_file_format_get(reg, "bmp"));
    testrun(ov_file_format_get(reg, "png"));
    testrun(ov_file_format_get(reg, "pdf"));
    testrun(ov_file_format_get(reg, "truetype"));

    testrun(ov_file_format_free_registry(&reg));

    // write invalid.json
    testrun(OV_FILE_SUCCESS == ov_file_write(files[items - 1],
                                             (uint8_t *)content[items - 1],
                                             strlen(content[items - 1]), "w"));

    // load all mime extensions
    testrun(ov_file_format_register_from_json_from_path(&reg, dir, "mime"));
    // check registry
    testrun(!ov_file_format_get(reg, "ogg audio"));
    testrun(!ov_file_format_get(reg, "ogg video"));
    testrun(!ov_file_format_get(reg, "ogg app"));
    testrun(!ov_file_format_get(reg, "jpeg"));
    testrun(!ov_file_format_get(reg, "html"));
    testrun(ov_file_format_get(reg, "bmp"));
    testrun(ov_file_format_get(reg, "png"));
    testrun(!ov_file_format_get(reg, "pdf"));
    testrun(!ov_file_format_get(reg, "truetype"));

    // load additonal json extensions
    testrun(!ov_file_format_register_from_json_from_path(&reg, dir, "json"));
    // check registry
    testrun(!ov_file_format_get(reg, "ogg audio"));
    testrun(!ov_file_format_get(reg, "ogg video"));
    testrun(!ov_file_format_get(reg, "ogg app"));
    testrun(!ov_file_format_get(reg, "jpeg"));
    testrun(!ov_file_format_get(reg, "html"));
    testrun(ov_file_format_get(reg, "bmp"));
    testrun(ov_file_format_get(reg, "png"));
    testrun(!ov_file_format_get(reg, "pdf"));
    testrun(!ov_file_format_get(reg, "truetype"));
    testrun(ov_file_format_free_registry(&reg));

    // try to load without extension
    testrun(reg == NULL);
    testrun(!ov_file_format_register_from_json_from_path(&reg, dir, NULL));
    testrun(reg == NULL);

    /* One of two is refused when it is registered: the other one is not
     * registered either */

    char too_long[OV_FILE_EXT_STRING_MAX + 1] = {0};
    memset(too_long, 'x', OV_FILE_EXT_STRING_MAX);

    for (size_t i = 0; i < 3; i++) {

        char pairs[1000] = {0};
        snprintf(pairs, sizeof(pairs),
                 "{\"good\":{\"mime\":\"a/b\",\"extension\":[\"good\"]},"
                 "\"%s\":{\"mime\":\"%s\",\"extension\":[\"%s\"]}}",
                 (0 == i) ? "a name of 21 letters." : "bad",
                 (1 == i) ? too_long : "a/b", (2 == i) ? too_long : "bad");

        char file[PATH_MAX] = {0};
        snprintf(file, sizeof(file), "%s/pairs.two", dir);
        testrun(OV_FILE_SUCCESS ==
                ov_file_write(file, (uint8_t *)pairs, strlen(pairs), "w"));
        testrun(!ov_file_format_register_from_json_from_path(&reg, dir, "two"));
        testrun(reg == NULL);
        testrun(0 == unlink(file));

        // a file which is there, and cannot be read
        testrun(0 == symlink("/nowhere/at/all", file));
        testrun(!ov_file_format_register_from_json_from_path(&reg, dir, "two"));
        testrun(reg == NULL);
        testrun(0 == unlink(file));
    }

    for (size_t i = 0; i < items; i++) {

        unlink(files[i]);
        free(files[i]);
    }
    rmdir(dir);
    free(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_format_as(void) {

    TODO(" ... to be implemented");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int count_open_descriptors(void) {

    int open_descriptors = 0;

    for (int fd = 0; fd < 1024; ++fd) {

        if (-1 != fcntl(fd, F_GETFD))
            ++open_descriptors;
    }

    return open_descriptors;
}

/*----------------------------------------------------------------------------*/

static int check_limits(void) {

    char dir[] = "/tmp/ov_file_format_XXXXXX";
    testrun(0 != mkdtemp(dir));

    /* More extensions than the descriptor has room for: nothing is written
     * behind its array, which is on the stack of the caller. */

    char path[PATH_MAX] = {0};
    int len = snprintf(path, sizeof(path), "%s/file", dir);

    for (int i = 0; i < 2 * OV_FILE_EXT_MAX; ++i) {
        len += snprintf(path + len, sizeof(path) - len, ".x%i", i);
    }

    FILE *file = fopen(path, "w");
    testrun(0 != file);
    fputc('a', file);
    fclose(file);

    ov_file_desc desc = ov_file_desc_from_path(path);
    testrun(1 == desc.bytes);
    testrun(0 == strcmp(desc.ext[0], "x39"));
    testrun(0 == strcmp(desc.ext[OV_FILE_EXT_MAX - 1], "x20"));

    testrun(0 == unlink(path));

    /* An extension which fills its array: no room for the 0 behind it.
     * (One of 255 octets cannot be created as a file: NAME_MAX.) */

    char long_ext[OV_FILE_EXT_STRING_MAX + 10] = {0};
    long_ext[0] = 'a';
    long_ext[1] = '.';
    memset(long_ext + 2, 'b', OV_FILE_EXT_STRING_MAX);

    desc = (ov_file_desc){0};
    testrun(!parse_extensions(&desc, long_ext, '/'));

    long_ext[2 + OV_FILE_EXT_STRING_MAX - 1] = 0;
    testrun(parse_extensions(&desc, long_ext, '/'));
    testrun(OV_FILE_EXT_STRING_MAX - 1 == strlen(desc.ext[0]));

    /* A file which is no UTF8: its descriptor stayed open */

    snprintf(path, sizeof(path), "%s/no_utf8", dir);

    file = fopen(path, "w");
    testrun(0 != file);
    fputc(0xff, file);
    fputc(0xfe, file);
    fclose(file);

    int open_descriptors = count_open_descriptors();

    for (int i = 0; i < 10; ++i) {
        testrun(!ov_file_encoding_is_utf8(path));
    }

    testrun(open_descriptors == count_open_descriptors());

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    /* An extension which is too long: the registration fails, and nothing
     * is left of it. (It aborted on an assertion of its error path, and
     * freed the name of the format which the registry held.) */

    ov_file_format_registry *reg = NULL;

    ov_file_format_parameter parameter = {.name = "format"};

    char const *extensions[] = {"ok", long_ext};
    long_ext[2 + OV_FILE_EXT_STRING_MAX - 1] = 'b';

    testrun(!ov_file_format_register(&reg, parameter, 2, extensions));
    testrun(0 == ov_file_format_get(reg, "format"));
    testrun(0 == ov_file_format_get_ext(reg, "ok"));

    /* A format which is registered once more with other extensions: the
     * old extensions must not point to the parameter which is freed. */

    char const *first[] = {"one", "two"};
    char const *second[] = {"two", "three"};

    testrun(ov_file_format_register(&reg, parameter, 2, first));

    const ov_file_format_parameter *registered =
        ov_file_format_get(reg, "format");
    testrun(0 != registered);
    testrun(registered == ov_file_format_get_ext(reg, "one"));
    testrun(registered == ov_file_format_get_ext(reg, "two"));

    testrun(ov_file_format_register(&reg, parameter, 2, second));

    registered = ov_file_format_get(reg, "format");
    testrun(0 != registered);
    testrun(0 == ov_file_format_get_ext(reg, "one"));
    testrun(registered == ov_file_format_get_ext(reg, "two"));
    testrun(registered == ov_file_format_get_ext(reg, "three"));

    testrun(ov_file_format_free_registry(&reg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint8_t marker_first[] = "first";
static uint8_t marker_second[] = "second";

static ov_buffer next_first(ov_format *f, size_t requested, void *data) {
    UNUSED(f);
    UNUSED(requested);
    UNUSED(data);
    return (ov_buffer){.start = marker_first, .length = sizeof(marker_first)};
}

static ov_buffer next_second(ov_format *f, size_t requested, void *data) {
    UNUSED(f);
    UNUSED(requested);
    UNUSED(data);
    return (ov_buffer){.start = marker_second, .length = sizeof(marker_second)};
}

/*----------------------------------------------------------------------------*/

static void *create_nothing(ov_format *f, void *options) {
    UNUSED(f);
    UNUSED(options);
    return 0;
}

/*----------------------------------------------------------------------------*/

static bool reads_marker(ov_file_format_registry *reg, uint8_t *marker) {

    uint8_t data[] = "data";

    ov_format *mem = ov_format_from_memory(data, sizeof(data), OV_READ);
    ov_format *fmt = ov_file_format_as(mem, "format", 0, reg);

    if (0 == fmt) {
        ov_format_close(mem);
        return false;
    }

    ov_buffer read = ov_format_payload_read_chunk_nocopy(fmt, 0);
    ov_format_close(fmt);

    return read.start == marker;
}

/*----------------------------------------------------------------------------*/

static bool write_file(char const *path, uint8_t const *content,
                       size_t length) {

    FILE *file = fopen(path, "w");

    if (0 == file)
        return false;

    bool ok = (length == fwrite(content, 1, length, file));
    return (0 == fclose(file)) && ok;
}

/*----------------------------------------------------------------------------*/

static int check_registration_checks(void) {

    ov_file_format_registry *reg = NULL;

    /* A registration which fails leaves the format registered before as it
     * was: the extensions are checked before its handler is replaced */

    ov_file_format_parameter first = {.name = "format",
                                      .handler.next_chunk = next_first};

    ov_file_format_parameter second = {.name = "format",
                                       .handler.next_chunk = next_second};

    char const *extensions[] = {"one"};

    testrun(ov_file_format_register(&reg, first, 1, extensions));
    testrun(reads_marker(reg, marker_first));

    char long_ext[OV_FILE_EXT_STRING_MAX + 1] = {0};
    memset(long_ext, 'e', OV_FILE_EXT_STRING_MAX);

    char const *bad_extensions[] = {"two", long_ext};

    testrun(!ov_file_format_register(&reg, second, 2, bad_extensions));
    testrun(reads_marker(reg, marker_first));
    testrun(0 == ov_file_format_get_ext(reg, "two"));
    testrun(ov_file_format_get(reg, "format") ==
            ov_file_format_get_ext(reg, "one"));

    // a handler which would leak its data is refused up front as well
    ov_file_format_parameter leaking = second;
    leaking.handler.create_data = create_nothing;

    testrun(!ov_file_format_register(&reg, leaking, 1, extensions));
    testrun(reads_marker(reg, marker_first));

    testrun(ov_file_format_register(&reg, second, 1, extensions));
    testrun(reads_marker(reg, marker_second));

    /* The format registry takes names of OV_FORMAT_TYPE_MAX_STR_LEN at
     * most: longer ones are refused here too */

    ov_file_format_parameter named = {0};
    memset(named.name, 'n', OV_FORMAT_TYPE_MAX_STR_LEN);

    testrun(ov_file_format_register(&reg, named, 1, (char const *[]){"n"}));

    named.name[OV_FORMAT_TYPE_MAX_STR_LEN] = 'n';
    testrun(!ov_file_format_register(&reg, named, 1, (char const *[]){"m"}));
    testrun(0 == ov_file_format_get(reg, named.name));
    testrun(0 == ov_file_format_get_ext(reg, "m"));

    // not terminated
    memset(named.name, 'n', sizeof(named.name));
    testrun(!ov_file_format_register(&reg, named, 0, 0));

    testrun(ov_file_format_free_registry(&reg));

    /* A MIME type of the maximum length is kept whole, not cut by one
     * char */

    char mime[OV_FILE_FORMAT_MIME_MAX + 1] = {0};
    memset(mime, 'm', OV_FILE_FORMAT_MIME_MAX);

    ov_value *json = ov_value_object();
    ov_value_object_set(json, OV_KEY_MIME, ov_value_string(mime));
    ov_value_object_set(json, OV_KEY_EXTENSION, ov_value_array());

    ov_file_format_parameter parameter = {0};
    char *array[OV_FILE_EXT_MAX] = {0};
    size_t size = OV_FILE_EXT_MAX;

    testrun(!ov_file_format_register_values_from_value(json, 0, &parameter,
                                                      &size, array));

    mime[OV_FILE_FORMAT_MIME_MAX - 1] = 0;
    ov_value_object_set(json, OV_KEY_MIME, ov_value_string(mime));

    testrun(ov_file_format_register_values_from_value(json, 0, &parameter,
                                                     &size, array));
    testrun(0 == strcmp(mime, parameter.mime));

    json = ov_value_free(json);

    /* Files with a format without extensions: refused by the check, not
     * when it is registered - after the formats before it */

    char dir[] = "/tmp/ov_file_format_XXXXXX";
    testrun(0 != mkdtemp(dir));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/formats.mime", dir);

    char content[4096] = "{";
    size_t len = 1;

    for (int i = 0; i < 20; ++i) {
        len += snprintf(content + len, sizeof(content) - len,
                        "\"f%i\":{\"mime\":\"a/b\",\"extension\":[\"e%i\"]},",
                        i, i);
    }

    len += snprintf(content + len, sizeof(content) - len,
                    "\"empty\":{\"mime\":\"a/b\",\"extension\":[]}}");

    testrun(write_file(path, (uint8_t *)content, len));

    testrun(!ov_file_format_register_from_json_from_path(&reg, dir, "mime"));

    for (int i = 0; i < 20; ++i) {
        char name[10] = {0};
        snprintf(name, sizeof(name), "f%i", i);
        testrun(0 == ov_file_format_get(reg, name));
    }

    testrun(ov_file_format_free_registry(&reg));

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_utf8_of_files(void) {

    char path[] = "/tmp/ov_file_format_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 < fd);
    close(fd);

    /* An empty file: mapping 0 octets failed */

    testrun(ov_file_encoding_is_utf8(path));

    /* Characters split between the pieces read: 3 octets each, the pieces
     * are no multiple of 3 */

    size_t length = 3 * 20000;
    uint8_t *content = calloc(1, length + 4);
    testrun(0 != content);

    for (size_t i = 0; i < length; i += 3) {
        // U+20AC, the Euro sign
        content[i] = 0xe2;
        content[i + 1] = 0x82;
        content[i + 2] = 0xac;
    }

    testrun(write_file(path, content, length));
    testrun(ov_file_encoding_is_utf8(path));

    // a character which is cut at the end of the file
    testrun(write_file(path, content, length - 1));
    testrun(!ov_file_encoding_is_utf8(path));

    // an invalid octet in a later piece
    content[length - 30] = 0xff;
    testrun(write_file(path, content, length));
    testrun(!ov_file_encoding_is_utf8(path));

    free(content);

    testrun(0 == unlink(path));

    /* A FIFO without a writer: the open blocked forever */

    testrun(0 == mkfifo(path, S_IRUSR | S_IWUSR));
    testrun(!ov_file_encoding_is_utf8(path));
    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_extension_handling(void) {

    ov_file_desc desc = {0};

    /* A path which ends with a dot has an empty extension: refused, and no
     * extension is left behind */

    snprintf(desc.ext[0], sizeof(desc.ext[0]), "old");
    testrun(!parse_extensions(&desc, "file.tar.", 0));
    testrun(0 == desc.ext[0][0]);

    testrun(parse_extensions(&desc, "file.TAR.Gz", 0));
    testrun(0 == strcmp("gz", desc.ext[0]));
    testrun(0 == strcmp("tar", desc.ext[1]));
    testrun(0 == desc.ext[2][0]);

    /* ... the same for a file which exists */

    char dir[] = "/tmp/ov_file_format_XXXXXX";
    testrun(0 != mkdtemp(dir));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/file.", dir);
    testrun(write_file(path, (uint8_t *)"abc", 3));

    testrun(-1 == ov_file_desc_from_path(path).bytes);
    testrun(-1 == ov_file_format_get_desc(0, path).desc.bytes);
    testrun(0 == unlink(path));

    /* Extensions are registered in lower case, items with a leading dot are
     * ignored, and the array ends at the first null item */

    ov_file_format_registry *reg = NULL;

    ov_file_format_parameter with_mime = {.name = "with", .mime = "a/with"};
    ov_file_format_parameter no_mime = {.name = "without"};

    char const *extensions[] = {"Mp3", ".dot", "X-1y", 0, "never"};

    testrun(ov_file_format_register(&reg, with_mime, 5, extensions));

    const ov_file_format_parameter *registered = ov_file_format_get(reg, "with");
    testrun(0 != registered);
    testrun(registered == ov_file_format_get_ext(reg, "mp3"));
    testrun(registered == ov_file_format_get_ext(reg, "x-1y"));
    testrun(registered == ov_file_format_get_ext(reg, "Mp3"));
    testrun(registered == ov_file_format_get_ext(reg, "X-1Y"));
    testrun(0 == ov_file_format_get_ext(reg, ".dot"));
    testrun(0 == ov_file_format_get_ext(reg, "dot"));
    testrun(0 == ov_file_format_get_ext(reg, "never"));

    testrun(ov_file_format_register(&reg, no_mime, 1, (char const *[]){"raw"}));

    /* A size without an array is refused */

    ov_file_format_parameter other = {.name = "other"};
    testrun(!ov_file_format_register(&reg, other, 1, 0));
    testrun(0 == ov_file_format_get(reg, "other"));

    /* A handler with create_data and free_data is accepted */

    other.handler.create_data = create_nothing;
    other.handler.free_data = ov_data_pointer_free;
    other.handler.next_chunk = next_first;
    testrun(ov_file_format_register(&reg, other, 0, 0));
    testrun(0 != ov_file_format_get(reg, "other"));

    /* get_desc: MIME of the extension, none for a format without MIME, none
     * for a file without extension */

    snprintf(path, sizeof(path), "%s/file.MP3", dir);
    testrun(write_file(path, (uint8_t *)"abcd", 4));
    ov_file_format_desc format = ov_file_format_get_desc(reg, path);
    testrun(4 == format.desc.bytes);
    testrun(0 == strcmp("mp3", format.desc.ext[0]));
    testrun(0 == strcmp("a/with", format.mime));
    testrun(0 == unlink(path));

    snprintf(path, sizeof(path), "%s/file.raw", dir);
    testrun(write_file(path, (uint8_t *)"ab", 2));
    format = ov_file_format_get_desc(reg, path);
    testrun(2 == format.desc.bytes);
    testrun(0 == strcmp("raw", format.desc.ext[0]));
    testrun(0 == format.mime[0]);
    testrun(0 == unlink(path));

    snprintf(path, sizeof(path), "%s/file", dir);
    testrun(write_file(path, (uint8_t *)"a", 1));
    format = ov_file_format_get_desc(reg, path);
    testrun(1 == format.desc.bytes);
    testrun(0 == format.desc.ext[0][0]);
    testrun(0 == format.mime[0]);
    testrun(0 == unlink(path));

    testrun(0 == rmdir(dir));

    /* Replacing a format forgets its extensions */

    testrun(ov_file_format_register(&reg, with_mime, 1,
                                    (char const *[]){"ogg"}));
    testrun(0 == ov_file_format_get_ext(reg, "mp3"));
    testrun(0 == ov_file_format_get_ext(reg, "x-1y"));
    testrun(ov_file_format_get(reg, "with") ==
            ov_file_format_get_ext(reg, "ogg"));

    /* forget_extensions_of: without dict or parameter nothing is done */

    forget_extensions_of(0, ov_file_format_get(reg, "with"));
    forget_extensions_of(reg->extensions, 0);
    testrun(ov_file_format_get(reg, "with") ==
            ov_file_format_get_ext(reg, "ogg"));

    forget_extensions_of(reg->extensions, ov_file_format_get(reg, "with"));
    testrun(0 == ov_file_format_get_ext(reg, "ogg"));
    testrun(0 != ov_file_format_get_ext(reg, "raw"));

    struct key_of_value found = {.value = reg};
    testrun(find_key_of_value(0, reg, &found));
    testrun(0 == found.key);
    testrun(find_key_of_value("key", &found, &found));
    testrun(0 == found.key);
    testrun(!find_key_of_value("key", reg, &found));
    testrun(0 == strcmp("key", found.key));

    /* Something which is no registry is not freed */

    uint64_t no_registry = 0;
    ov_file_format_registry *fake = (ov_file_format_registry *)&no_registry;

    testrun(&no_registry == free_registry(&no_registry));
    testrun(!ov_file_format_free_registry(&fake));
    testrun((void *)&no_registry == (void *)fake);

    testrun(ov_file_format_free_registry(&reg));
    testrun(0 == reg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_json_validation(void) {

    /* check_mime_object: an object with exactly a MIME string and an array
     * of extension strings */

    struct {
        char const *json;
        bool valid;
    } objects[] = {
        {"{\"mime\":\"a/b\",\"extension\":[\"one\",\"two\"]}", true},
        {"{\"mime\":\"a/b\",\"extension\":[]}", true},
        {"[\"mime\",\"extension\"]", false},
        {"{\"mime\":\"a/b\"}", false},
        {"{\"mime\":\"a/b\",\"extension\":[],\"more\":1}", false},
        {"{\"other\":\"a/b\",\"extension\":[]}", false},
        {"{\"mime\":1,\"extension\":[]}", false},
        {"{\"mime\":\"a/b\",\"other\":[]}", false},
        {"{\"mime\":\"a/b\",\"extension\":\"one\"}", false},
        {"{\"mime\":\"a/b\",\"extension\":[\"one\",2]}", false},
    };

    for (size_t i = 0; i < sizeof(objects) / sizeof(objects[0]); ++i) {

        ov_value *value = ov_value_json_decode(objects[i].json);
        testrun(0 != value);
        testrun(objects[i].valid == check_mime_object(value));
        value = ov_value_free(value);
    }

    ov_value *string = ov_value_string("string");
    ov_value *number = ov_value_int(1);
    int unused = 0;

    testrun(check_is_json_string(0, string, 0));
    testrun(check_is_json_string(0, string, &unused));
    testrun(!check_is_json_string(0, number, 0));
    testrun(!check_is_json_string(0, number, &unused));

    string = ov_value_free(string);
    number = ov_value_free(number);

    /* check_pairs: 1 to 255 extensions are required in addition */

    ov_value *pair =
        ov_value_json_decode("{\"mime\":\"a/b\",\"extension\":[\"one\"]}");
    testrun(0 != pair);

    testrun(check_pairs(0, pair, 0));
    testrun(check_pairs("name", pair, 0));
    testrun(check_pairs("name", pair, &unused));

    ov_value *array = ov_value_object_get(pair, OV_KEY_EXTENSION);

    for (size_t i = 1; i < 255; ++i) {
        testrun(ov_value_array_push(array, ov_value_string("e")));
    }

    testrun(255 == ov_value_array_count(array));
    testrun(check_pairs("name", pair, 0));

    testrun(ov_value_array_push(array, ov_value_string("e")));
    testrun(!check_pairs("name", pair, 0));

    /* ... and that many are refused by register_pairs as well, nothing is
     * registered */

    ov_file_format_registry *reg = NULL;

    testrun(!register_pairs("name", pair, &reg));
    testrun(0 == reg);

    pair = ov_value_free(pair);

    pair = ov_value_json_decode("{\"mime\":\"a/b\",\"extension\":[]}");
    testrun(!check_pairs("name", pair, 0));
    testrun(!register_pairs("name", pair, &reg));
    testrun(0 == reg);
    pair = ov_value_free(pair);

    pair = ov_value_json_decode("{\"mime\":1,\"extension\":[\"one\"]}");
    testrun(!check_pairs("name", pair, 0));
    testrun(!register_pairs("name", pair, &reg));
    testrun(0 == reg);
    pair = ov_value_free(pair);

    // an extension which is no string
    pair = ov_value_json_decode("{\"mime\":\"a/b\",\"extension\":[\"one\",2]}");
    testrun(!register_pairs("name", pair, &reg));
    testrun(0 == reg);
    pair = ov_value_free(pair);

    /* validate_file_content_is_mime_format: each format of a file */

    ov_value *file = ov_value_json_decode(
        "{\"one\":{\"mime\":\"a/b\",\"extension\":[\"one\"]},"
        "\"two\":{\"mime\":\"a/c\",\"extension\":[\"two\",\"zwei\"]}}");
    testrun(0 != file);

    testrun(validate_file_content_is_mime_format(0, file, 0));
    testrun(validate_file_content_is_mime_format("file", file, 0));

    testrun(ov_value_object_set(
        file, "three", ov_value_json_decode("{\"mime\":\"a/d\"}")));

    testrun(!validate_file_content_is_mime_format("file", file, 0));
    testrun(!validate_file_content_is_mime_format("file", file, &unused));

    /* register_file_content: key, content and registry are required */

    testrun(register_file_content(0, 0, 0));
    testrun(!register_file_content("file", 0, &reg));
    testrun(!register_file_content("file", file, 0));
    testrun(0 == reg);

    file = ov_value_free(file);

    file = ov_value_json_decode(
        "{\"one\":{\"mime\":\"a/b\",\"extension\":[\"one\"]},"
        "\"two\":{\"mime\":\"a/c\",\"extension\":[\"two\",\"ZWEI\"]}}");

    testrun(register_file_content("file", file, &reg));
    testrun(0 != reg);

    const ov_file_format_parameter *two = ov_file_format_get(reg, "two");
    testrun(0 != two);
    testrun(0 == strcmp("a/c", two->mime));
    testrun(0 == strcmp("two", two->name));
    testrun(two == ov_file_format_get_ext(reg, "two"));
    testrun(two == ov_file_format_get_ext(reg, "zwei"));
    testrun(ov_file_format_get(reg, "one") == ov_file_format_get_ext(reg, "one"));

    file = ov_value_free(file);

    /* register_pairs: no key is skipped, name and MIME are limited */

    pair = ov_value_json_decode("{\"mime\":\"a/b\",\"extension\":[\"long\"]}");

    testrun(register_pairs(0, pair, &reg));
    testrun(0 == ov_file_format_get_ext(reg, "long"));

    char long_name[OV_FILE_FORMAT_TYPE_NAME_MAX + 1] = {0};
    memset(long_name, 'n', OV_FILE_FORMAT_TYPE_NAME_MAX);

    testrun(!register_pairs(long_name, pair, &reg));
    testrun(0 == ov_file_format_get_ext(reg, "long"));

    char long_mime[OV_FILE_FORMAT_MIME_MAX + 1] = {0};
    memset(long_mime, 'm', OV_FILE_FORMAT_MIME_MAX);

    testrun(ov_value_object_set(pair, OV_KEY_MIME, ov_value_string(long_mime)));
    testrun(!register_pairs("long", pair, &reg));
    testrun(0 == ov_file_format_get(reg, "long"));
    testrun(0 == ov_file_format_get_ext(reg, "long"));

    long_mime[OV_FILE_FORMAT_MIME_MAX - 1] = 0;
    testrun(ov_value_object_set(pair, OV_KEY_MIME, ov_value_string(long_mime)));
    testrun(register_pairs("long", pair, &reg));
    testrun(0 != ov_file_format_get(reg, "long"));
    testrun(0 == strcmp(long_mime, ov_file_format_get(reg, "long")->mime));
    testrun(ov_file_format_get(reg, "long") ==
            ov_file_format_get_ext(reg, "long"));

    /* ov_file_format_register_values_from_value: the name is limited too */

    ov_file_format_parameter parameter = {0};
    char *items[OV_FILE_EXT_MAX] = {0};
    size_t size = OV_FILE_EXT_MAX;

    testrun(ov_value_object_set(pair, OV_KEY_MIME, ov_value_string("a/b")));

    testrun(!ov_file_format_register_values_from_value(pair, long_name,
                                                      &parameter, &size, items));

    testrun(ov_file_format_register_values_from_value(pair, "short", &parameter,
                                                     &size, items));
    testrun(1 == size);
    testrun(0 == strcmp("long", items[0]));
    testrun(0 == strcmp("short", parameter.name));
    testrun(0 == strcmp("a/b", parameter.mime));

    // more extensions than the array takes
    size = 0;
    testrun(!ov_file_format_register_values_from_value(pair, "short",
                                                      &parameter, &size, items));

    pair = ov_value_free(pair);

    /* ov_file_format_register_values_to_value: the array ends at the first
     * null item, no MIME is no key */

    ov_file_format_parameter no_mime = {.name = "none"};
    char const *out_items[] = {"one", "two", 0, "never"};

    ov_value *out = ov_file_format_register_values_to_value(no_mime, 4, out_items);
    testrun(0 != out);
    testrun(1 == ov_value_object_count(out));
    testrun(0 == ov_value_object_get(out, OV_KEY_MIME));

    array = ov_value_object_get(out, OV_KEY_EXTENSION);
    testrun(2 == ov_value_array_count(array));
    testrun(0 == strcmp("one", ov_value_get_string(ov_value_array_get(array, 0))));
    testrun(0 == strcmp("two", ov_value_get_string(ov_value_array_get(array, 1))));

    out = ov_value_free(out);

    testrun(0 == ov_file_format_register_values_to_value(no_mime, 0, out_items));
    testrun(0 == ov_file_format_register_values_to_value(no_mime, 4, 0));

    testrun(ov_file_format_free_registry(&reg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_json_dir(void) {

    testrun(0 == read_json_dir(0, "mime"));
    testrun(0 == read_json_dir("/tmp/ov_file_format_no_such_dir", "mime"));

    char dir[] = "/tmp/ov_file_format_XXXXXX";
    testrun(0 != mkdtemp(dir));

    // nothing to read
    testrun(0 == read_json_dir(dir, "mime"));
    testrun(0 == read_json_dir(dir, 0));

    char valid[PATH_MAX] = {0};
    char other[PATH_MAX] = {0};
    char hidden[PATH_MAX] = {0};
    char broken[PATH_MAX] = {0};
    char only_ext[PATH_MAX] = {0};
    char no_dot[PATH_MAX] = {0};
    char subdir[PATH_MAX] = {0};

    snprintf(valid, sizeof(valid), "%s/valid.mime", dir);
    snprintf(other, sizeof(other), "%s/other.json", dir);
    snprintf(hidden, sizeof(hidden), "%s/.hidden.mime", dir);
    snprintf(broken, sizeof(broken), "%s/broken.mime", dir);
    snprintf(only_ext, sizeof(only_ext), "%s/mime", dir);
    snprintf(no_dot, sizeof(no_dot), "%s/xmime", dir);
    snprintf(subdir, sizeof(subdir), "%s/dir.mime", dir);

    char const *one = "{\"one\":{\"mime\":\"a/b\",\"extension\":[\"one\"]}}";
    char const *two = "{\"two\":{\"mime\":\"a/c\",\"extension\":[\"two\"]}}";
    char const *three = "{\"three\":{\"mime\":\"a/d\",\"extension\":[\"x\"]}}";

    testrun(write_file(valid, (uint8_t *)one, strlen(one)));
    testrun(write_file(other, (uint8_t *)two, strlen(two)));
    testrun(write_file(hidden, (uint8_t *)three, strlen(three)));
    testrun(write_file(broken, (uint8_t *)"{\"one\":", 7));
    testrun(write_file(only_ext, (uint8_t *)three, strlen(three)));
    testrun(write_file(no_dot, (uint8_t *)three, strlen(three)));
    testrun(0 == mkdir(subdir, S_IRWXU));

    /* Only regular files which are not hidden and end with ".<ext>" are read.
     * One of them without valid JSON: nothing is read, it is not just left
     * out with the formats of it missing. */

    ov_value *content = read_json_dir(dir, "mime");
    testrun(0 == content);
    testrun(0 == unlink(broken));

    content = read_json_dir(dir, "mime");
    testrun(0 != content);
    testrun(1 == ov_value_object_count(content));

    ov_value *file = ov_value_object_get(content, "valid.mime");
    testrun(0 != file);
    testrun(0 != ov_value_object_get(file, "one"));

    content = ov_value_free(content);

    /* Without extension each file which is not hidden is read */

    content = read_json_dir(dir, 0);
    testrun(0 != content);
    testrun(4 == ov_value_object_count(content));
    testrun(0 != ov_value_object_get(content, "valid.mime"));
    testrun(0 != ov_value_object_get(content, "other.json"));
    testrun(0 != ov_value_object_get(content, "mime"));
    testrun(0 != ov_value_object_get(content, "xmime"));
    testrun(0 == ov_value_object_get(content, ".hidden.mime"));
    testrun(0 == ov_value_object_get(content, "broken.mime"));
    testrun(0 == ov_value_object_get(content, "dir.mime"));

    content = ov_value_free(content);

    /* ... which is what is registered */

    ov_file_format_registry *reg = NULL;

    testrun(ov_file_format_register_from_json_from_path(&reg, dir, "mime"));
    testrun(0 != ov_file_format_get(reg, "one"));
    testrun(0 == ov_file_format_get(reg, "two"));
    testrun(0 == ov_file_format_get(reg, "three"));

    testrun(ov_file_format_free_registry(&reg));

    testrun(0 == unlink(valid));
    testrun(0 == unlink(other));
    testrun(0 == unlink(hidden));
    testrun(0 == unlink(only_ext));
    testrun(0 == unlink(no_dot));
    testrun(0 == rmdir(subdir));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_file_format", check_limits, check_registration_checks,
            check_extension_handling, check_json_validation, check_json_dir,
            check_utf8_of_files, check_parse_extensions,
            test_ov_file_encoding_is_utf8, test_ov_file_format_register,
            test_ov_file_format_free_registry, test_ov_file_desc_from_path,
            test_ov_file_format_get_desc, test_ov_file_format_get,
            test_ov_file_format_get_ext, test_ov_file_format_as,
            check_parallel_requests,
            test_ov_file_format_register_values_to_value,
            test_ov_file_format_register_from_json_from_path,
            test_ov_file_format_register_values_from_value);
