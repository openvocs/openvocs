/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_file_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-07-23

        @ingroup        ov_base

        @brief          Unit tests of ov_file


        ------------------------------------------------------------------------
*/

#include "ov_file.c"
#include <dirent.h>
#include <limits.h>
#include "../../include/ov_string.h"
#include <ov_test/ov_test.h>
#include <ov_test/ov_test_file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_file_read(void) {

    /* A buffer which is just big enough, and one which is not */
    const char *exact = "/tmp/ov_file_test_exact";
    testrun(OV_FILE_SUCCESS ==
            ov_file_write(exact, (const uint8_t *)"12345678", 8, "w"));
    for (size_t have = 7; have < 12; have++) {
        uint8_t given[16];
        memset(given, 'x', sizeof(given));
        uint8_t *to = given;
        size_t bytes = have;
        testrun(((7 == have) ? OV_FILE_MEMORY_ERROR : OV_FILE_SUCCESS) ==
                ov_file_read(exact, &to, &bytes));
        testrun('x' == given[have]);
        if (7 == have)
            continue;
        testrun(8 == bytes);
        testrun(0 == memcmp(given, "12345678", 8));
        testrun((8 == have) || (0 == given[8]));
    }
    testrun(0 == unlink(exact));

    char *path = ov_test_get_resource_path("resources/JSON/json.ok1");
    uint8_t *buffer = NULL;
    size_t size = 0;

    testrun(OV_FILE_ERROR == ov_file_read(NULL, NULL, NULL));
    testrun(OV_FILE_ERROR == ov_file_read(NULL, &buffer, &size));
    testrun(OV_FILE_ERROR == ov_file_read(path, NULL, &size));
    testrun(OV_FILE_ERROR == ov_file_read(path, &buffer, NULL));

    testrun(OV_FILE_SUCCESS == ov_file_read(path, &buffer, &size));
    testrun(buffer);
    testrun(size > 0);
    testrun(NULL != memchr(buffer, '{', size));
    testrun(NULL != memchr(buffer, '}', size));

    free(path);

    path = ov_test_get_resource_path("resources/"
                                     "not_existing12131134524124124315");

    free(buffer);
    buffer = NULL;
    size = 0;

    ov_file_handle_state r = ov_file_read(path, &buffer, &size);

    testrun(OV_FILE_SUCCESS != r);
    testrun(NULL == buffer);
    testrun(0 == size);

    free(path);

    path = "not valid";
    testrun(OV_FILE_SUCCESS != ov_file_read(path, &buffer, &size));
    testrun(NULL == buffer);
    testrun(0 == size);

    testrun_log("PERMISSION CHECKS NOT DONE");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_read_check_bytes(void) {

    uint8_t *content = (uint8_t *)"something unimportant, but some bytes";

    char *files[] = {ov_test_get_resource_path("resources/afddd.testfile"),
                     ov_test_get_resource_path("resources/dnoaofa.testfile"),
                     ov_test_get_resource_path("resources/vnijfisfn.testfile"),
                     ov_test_get_resource_path("resources/fonff.testfile"),
                     ov_test_get_resource_path("resources/af.testfile"),
                     ov_test_get_resource_path("resources/1.testfile"),
                     ov_test_get_resource_path("resources/afafffsf.testfile"),
                     ov_test_get_resource_path("resources/dd.testfile")};

    ssize_t items = sizeof(files) / sizeof(files[0]);
    testrun(items > 0);

    FILE *fp = 0;

    for (ssize_t i = 0; i < items; i++) {

        unlink(files[i]);

        if (0 == i) {

            fp = fopen(files[i], "w");
            testrun(fp);
            fclose(fp);

        } else {

            testrun(OV_FILE_SUCCESS ==
                    ov_file_write(files[i], content, i, "w"));
        }

        testrun(NULL == ov_file_read_check(files[i]));
        testrun(i == ov_file_read_check_get_bytes(files[i]));
    }

    char *p = ov_test_get_resource_path(0);
    // check -1 on dir
    testrun(-1 == ov_file_read_check_get_bytes(p));

    free(p);

    // check -1 on non existing
    p = ov_test_get_resource_path("resources/"
                                  "this_file_shall_not_exists_fajfnafnf");
    unlink(p);
    testrun(-1 == ov_file_read_check_get_bytes(p));

    free(p);
    p = 0;
    // check no read permission

    /* Permission test not running under CI/CD gitlab-runner 14.x
        testrun(0 == chmod(files[1], S_IWUSR | S_IXUSR));
        testrun(NULL != ov_file_read_check(files[1]));
        testrun(-1 == ov_file_read_check_get_bytes(files[1]));
    */
    for (ssize_t i = 0; i < items; i++) {
        unlink(files[i]);
        free(files[i]);
        files[i] = 0;
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_file_exists(void) {

    testrun(!ov_file_exists(0));
    testrun(ov_file_exists("/tmp"));
    testrun(!ov_file_exists("/abracadabra"));

    char *test_file = tempnam("/tmp", "ov_file_test");
    testrun(0 != test_file);

    testrun(!ov_file_exists(test_file));

    testrun(OV_FILE_SUCCESS == ov_file_write(test_file, (uint8_t *)test_file,
                                             strlen(test_file), 0));

    testrun(ov_file_exists(test_file));

    unlink(test_file);

    free(test_file);
    test_file = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_write(void) {

    char *path = ov_test_get_resource_path("resources/testfile");
    uint8_t *buffer = (uint8_t *)"test";
    size_t size = 4;

    uint8_t *out = NULL;
    size_t len = 0;

    unlink(path);

    testrun(OV_FILE_ERROR == ov_file_write(NULL, NULL, 0, NULL));
    testrun(OV_FILE_ERROR == ov_file_write(NULL, buffer, size, NULL));
    testrun(OV_FILE_ERROR == ov_file_write(path, NULL, size, NULL));
    testrun(OV_FILE_ERROR == ov_file_write(path, buffer, 0, NULL));

    testrun(-1 == access(path, R_OK));

    testrun(OV_FILE_SUCCESS == ov_file_write(path, buffer, size, NULL));
    testrun(OV_FILE_SUCCESS == ov_file_read(path, &out, &len));

    testrun(len == size);
    testrun(0 == memcmp(out, buffer, size));
    free(out);
    out = NULL;

    // check append
    testrun(OV_FILE_SUCCESS == ov_file_write(path, buffer, size, "a"));
    testrun(OV_FILE_SUCCESS == ov_file_read(path, &out, &len));

    testrun(len == 2 * size);
    testrun(0 == memcmp(out, "testtest", len));
    free(out);
    out = NULL;

    // check override
    testrun(OV_FILE_SUCCESS == ov_file_write(path, buffer, size, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_read(path, &out, &len));

    testrun(len == size);
    testrun(0 == memcmp(out, buffer, size));
    free(out);
    out = NULL;

    // check symlink rejection (O_NOFOLLOW) without clobbering target
    char target[] = "/tmp/ov_file_write_sym_target_XXXXXX";
    int tfd = mkstemp(target);
    testrun(-1 < tfd);
    testrun(4 == write(tfd, "keep", 4));
    close(tfd);

    char link_path[PATH_MAX] = {0};
    snprintf(link_path, sizeof(link_path), "%s.link", target);
    unlink(link_path);
    testrun(0 == symlink(target, link_path));

    testrun(OV_FILE_FAILURE ==
            ov_file_write(link_path, (const uint8_t *)"over", 4, "w"));
    testrun(OV_FILE_FAILURE ==
            ov_file_write(link_path, (const uint8_t *)"over", 4, "a"));
    testrun(OV_FILE_FAILURE ==
            ov_file_write(link_path, (const uint8_t *)"over", 4, NULL));

    // target content must remain untouched
    testrun(OV_FILE_SUCCESS == ov_file_read(target, &out, &len));
    testrun(4 == len);
    testrun(0 == memcmp(out, "keep", 4));
    free(out);
    out = NULL;

    // unsupported mode must fail cleanly
    testrun(OV_FILE_FAILURE ==
            ov_file_write(target, (const uint8_t *)"over", 4, "r"));

    unlink(link_path);
    unlink(target);

    free(path);
    path = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_file_get_16(void) {

    const uint16_t test_in[] = {0x1122, 0x3344};
    const uint16_t ref_swapped[] = {0x2211, 0x4433};

    uint8_t *test_in_ptr = (uint8_t *)test_in;

    uint16_t out = 0;
    size_t length = 2;

    testrun(!ov_file_get_16(0, 0, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(&out, 0, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(0, &test_in_ptr, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(&out, &test_in_ptr, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 0;

    testrun(!ov_file_get_16(0, 0, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 2;

    testrun(!ov_file_get_16(0, 0, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(&out, 0, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 0;
    testrun(!ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 1;
    testrun(!ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(1 == length);

    length = 4;
    testrun(ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in[0] == out);
    testrun((uint16_t *)test_in_ptr == test_in + 1);
    testrun(2 == length);

    testrun(ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in[1] == out);
    testrun((uint16_t *)test_in_ptr == test_in + 2);
    testrun(0 == length);

    /**************************************************************************
     *                                 Swap bytes
     **************************************************************************/

    test_in_ptr = (uint8_t *)test_in;

    out = 0;
    length = 2;

    testrun(!ov_file_get_16(0, 0, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(&out, 0, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(0, &test_in_ptr, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    testrun(!ov_file_get_16(&out, &test_in_ptr, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 0;
    testrun(!ov_file_get_16(0, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 2;

    testrun(!ov_file_get_16(0, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 0;
    testrun(!ov_file_get_16(&out, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 2;
    testrun(!ov_file_get_16(&out, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 0;
    testrun(!ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 1;
    testrun(!ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(1 == length);

    length = 4;
    testrun(ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(ref_swapped[0] == out);
    testrun(test_in_ptr == (uint8_t *)(test_in + 1));
    testrun(2 == length);

    testrun(ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(ref_swapped[1] == out);
    testrun(test_in_ptr == (uint8_t *)(test_in + 2));
    testrun(0 == length);

    /*************************************************************************
                               Dedicated LE / BE
     ************************************************************************/

    /* Should be 0x1122 if properly converted from LE/BE */
    const uint8_t test_in_le[] = {0x22, 0x11};
    const uint8_t test_in_be[] = {0x11, 0x22};

    length = sizeof(test_in_le) / sizeof(test_in_le[0]);

    test_in_ptr = (uint8_t *)test_in_le;

    testrun(ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_LITTLE_ENDIAN));
    testrun(0x1122 == out);
    testrun(test_in_ptr == (uint8_t *)(test_in_le + sizeof(uint16_t)));
    testrun(0 == length);

    length = sizeof(test_in_be) / sizeof(test_in_be[0]);

    test_in_ptr = (uint8_t *)test_in_be;

    testrun(ov_file_get_16(&out, &test_in_ptr, &length, OV_FILE_BIG_ENDIAN));
    testrun(0x1122 == out);
    testrun(test_in_ptr == (uint8_t *)(test_in_be + sizeof(uint16_t)));
    testrun(0 == length);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_file_get_32(void) {

    const uint32_t test_in[] = {0x11223344, 0x55667788};
    const uint32_t ref_swapped[] = {0x44332211, 0x88776655};

    uint8_t *test_in_ptr = (uint8_t *)test_in;

    uint32_t out = 0;
    size_t length = 4;

    testrun(!ov_file_get_32(0, 0, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(&out, 0, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(0, &test_in_ptr, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(&out, &test_in_ptr, 0, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    length = 0;

    testrun(!ov_file_get_32(0, 0, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 4;

    testrun(!ov_file_get_32(0, 0, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(&out, 0, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    length = 0;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 1;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(1 == length);

    length = 2;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 3;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(3 == length);

    length = 8;
    testrun(ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in[0] == out);
    testrun((uint32_t *)test_in_ptr == test_in + 1);
    testrun(4 == length);

    testrun(ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_RAW));
    testrun(test_in[1] == out);
    testrun((uint32_t *)test_in_ptr == test_in + 2);
    testrun(0 == length);

    /**************************************************************************
     *                                 Swap bytes
     **************************************************************************/

    test_in_ptr = (uint8_t *)test_in;

    out = 0;
    length = 4;

    testrun(!ov_file_get_32(0, 0, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(&out, 0, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(0, &test_in_ptr, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    testrun(!ov_file_get_32(&out, &test_in_ptr, 0, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    length = 0;
    testrun(!ov_file_get_32(0, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 4;

    testrun(!ov_file_get_32(0, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    length = 0;
    testrun(!ov_file_get_32(&out, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 4;
    testrun(!ov_file_get_32(&out, 0, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(4 == length);

    length = 0;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(0 == length);

    length = 1;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(1 == length);

    length = 2;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(2 == length);

    length = 3;
    testrun(!ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(test_in_ptr == (uint8_t *)test_in);
    testrun(3 == length);

    length = 8;
    testrun(ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(ref_swapped[0] == out);
    testrun(test_in_ptr == (uint8_t *)(test_in + 1));
    testrun(4 == length);

    testrun(ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_SWAP_BYTES));
    testrun(ref_swapped[1] == out);
    testrun(test_in_ptr == (uint8_t *)(test_in + 2));
    testrun(0 == length);

    /*************************************************************************
                               Dedicated LE / BE
     ************************************************************************/

    /* Should be 0x11223344 if properly converted from LE/BE */
    const uint8_t test_in_le[] = {0x44, 0x33, 0x22, 0x11};
    const uint8_t test_in_be[] = {0x11, 0x22, 0x33, 0x44};

    length = sizeof(test_in_le) / sizeof(test_in_le[0]);

    test_in_ptr = (uint8_t *)test_in_le;

    testrun(ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_LITTLE_ENDIAN));
    testrun(0x11223344 == out);
    testrun(test_in_ptr == (uint8_t *)(test_in_le + sizeof(uint32_t)));
    testrun(0 == length);

    length = sizeof(test_in_be) / sizeof(test_in_be[0]);

    test_in_ptr = (uint8_t *)test_in_be;

    testrun(ov_file_get_32(&out, &test_in_ptr, &length, OV_FILE_BIG_ENDIAN));
    testrun(0x11223344 == out);
    testrun(test_in_ptr == (uint8_t *)(test_in_be + sizeof(uint32_t)));
    testrun(0 == length);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_file_write_16(void) {

    uint8_t ref[2] = {0x12, 0xab};
    uint8_t swap[2] = {0xab, 0x12};
    uint8_t le[2] = {0x12, 0xab};
    uint8_t be[2] = {0xab, 0x12};

    uint16_t test_val = 0;
    test_val = *(uint16_t *)ref;

    uint16_t output[2 + 2 + 2 + 2] = {0};
    size_t output_len = sizeof(output);
    uint8_t *out_ptr = (uint8_t *)output;

    testrun(!ov_file_write_16(0, 0, 0));
    testrun(!ov_file_write_16(&out_ptr, 0, 0));
    testrun(!ov_file_write_16(0, &output_len, 0));

    testrun(ov_file_write_16(&out_ptr, &output_len, test_val));
    testrun(output_len == sizeof(output) - sizeof(uint16_t));
    testrun(out_ptr == (uint8_t *)(output + 1));
    testrun(test_val == output[0]);

    testrun(ov_file_write_16(&out_ptr, &output_len, OV_SWAP_16(test_val)));
    testrun(output_len == sizeof(output) - 2 * sizeof(uint16_t));
    testrun(out_ptr == (uint8_t *)(output + 2));
    testrun(0 == memcmp(swap, output + 1, sizeof(uint16_t)));

    testrun(ov_file_write_16(&out_ptr, &output_len, OV_H16TOLE(test_val)));
    testrun(output_len == sizeof(output) - 3 * sizeof(uint16_t));
    testrun(out_ptr == (uint8_t *)(output + 3));
    testrun(0 == memcmp(le, output + 2, sizeof(uint16_t)));

    testrun(ov_file_write_16(&out_ptr, &output_len, OV_H16TOBE(test_val)));
    testrun(output_len == sizeof(output) - 4 * sizeof(uint16_t));
    testrun(out_ptr == (uint8_t *)(output + 4));
    testrun(0 == memcmp(be, output + 3, sizeof(uint16_t)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_file_write_32(void) {

    uint8_t ref[4] = {0x12, 0xab, 0x34, 0xcd};
    uint8_t swap[4] = {0xcd, 0x34, 0xab, 0x12};
    uint8_t le[4] = {0x12, 0xab, 0x34, 0xcd};
    uint8_t be[4] = {0xcd, 0x34, 0xab, 0x12};

    uint32_t test_val = 0;
    test_val = *(uint32_t *)ref;

    uint32_t output[4 + 4 + 4 + 4] = {0};
    size_t output_len = sizeof(output);
    uint8_t *out_ptr = (uint8_t *)output;

    testrun(!ov_file_write_32(0, 0, 0));
    testrun(!ov_file_write_32(&out_ptr, 0, 0));
    testrun(!ov_file_write_32(0, &output_len, 0));

    testrun(ov_file_write_32(&out_ptr, &output_len, test_val));
    testrun(output_len == sizeof(output) - sizeof(uint32_t));
    testrun(out_ptr == (uint8_t *)(output + 1));
    testrun(test_val == output[0]);

    testrun(ov_file_write_32(&out_ptr, &output_len, OV_SWAP_32(test_val)));
    testrun(output_len == sizeof(output) - 2 * sizeof(uint32_t));
    testrun(out_ptr == (uint8_t *)(output + 2));
    testrun(0 == memcmp(swap, output + 1, sizeof(uint32_t)));

    testrun(ov_file_write_32(&out_ptr, &output_len, OV_H32TOLE(test_val)));
    testrun(output_len == sizeof(output) - 3 * sizeof(uint32_t));
    testrun(out_ptr == (uint8_t *)(output + 3));
    testrun(0 == memcmp(le, output + 2, sizeof(uint32_t)));

    testrun(ov_file_write_32(&out_ptr, &output_len, OV_H32TOBE(test_val)));
    testrun(output_len == sizeof(output) - 4 * sizeof(uint32_t));
    testrun(out_ptr == (uint8_t *)(output + 4));
    testrun(0 == memcmp(be, output + 3, sizeof(uint32_t)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_read_partial(void) {

    /* from and to come from HTTP Range headers and must be checked:
     * from > to would make the size wrap around to nearly SIZE_MAX. */

    char path[] = "/tmp/ov_file_read_partial_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 < fd);
    testrun(10 == write(fd, "0123456789", 10));
    close(fd);

    uint8_t *buffer = NULL;
    size_t size = 0;
    size_t all = 0;

    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(NULL, &buffer, &size, 0, 0, &all));
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, NULL, &size, 0, 0, &all));
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, NULL, 0, 0, &all));
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, 0, 0, NULL));
    testrun(NULL == buffer);

    // [2, 5)
    testrun(OV_FILE_SUCCESS ==
            ov_file_read_partial(path, &buffer, &size, 2, 5, &all));
    testrun(buffer);
    testrun(3 == size);
    testrun(10 == all);
    testrun(0 == memcmp(buffer, "234", 3));
    testrun(0 == buffer[3]);
    buffer = ov_data_pointer_free(buffer);

    // to 0: up to the end
    testrun(OV_FILE_SUCCESS ==
            ov_file_read_partial(path, &buffer, &size, 7, 0, &all));
    testrun(3 == size);
    testrun(10 == all);
    testrun(0 == memcmp(buffer, "789", 3));
    buffer = ov_data_pointer_free(buffer);

    // whole file
    testrun(OV_FILE_SUCCESS ==
            ov_file_read_partial(path, &buffer, &size, 0, 10, &all));
    testrun(10 == size);
    testrun(0 == memcmp(buffer, "0123456789", 10));
    buffer = ov_data_pointer_free(buffer);

    // empty range at the end
    testrun(OV_FILE_SUCCESS ==
            ov_file_read_partial(path, &buffer, &size, 10, 10, &all));
    testrun(0 == size);
    buffer = ov_data_pointer_free(buffer);

    // from behind to
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, 6, 5, &all));
    testrun(NULL == buffer);

    // from behind the end, to 0
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, 11, 0, &all));
    testrun(NULL == buffer);

    // to behind the end
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, 0, 11, &all));
    testrun(NULL == buffer);

    // negative numbers of a Range header
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, (size_t)-1, 0, &all));
    testrun(NULL == buffer);
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, 0, (size_t)-1, &all));
    testrun(NULL == buffer);

    // fill mode
    uint8_t fill[4] = {0};
    buffer = fill;
    size = sizeof(fill);
    testrun(OV_FILE_SUCCESS ==
            ov_file_read_partial(path, &buffer, &size, 1, 5, &all));
    testrun(fill == buffer);
    testrun(4 == size);
    testrun(0 == memcmp(fill, "1234", 4));

    // buffer too small, not written
    memset(fill, 'x', sizeof(fill));
    size = sizeof(fill);
    testrun(OV_FILE_MEMORY_ERROR ==
            ov_file_read_partial(path, &buffer, &size, 0, 5, &all));
    testrun(fill == buffer);
    testrun(0 == memcmp(fill, "xxxx", 4));

    unlink(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_write_bounds(void) {

    /* ov_file_write_32 writes 4 bytes and checks for 4: the last bytes of
     * a buffer are not overrun, the length left does not wrap. Buffers of
     * the exact size, checked by AddressSanitizer. */

    for (size_t size = 0; size < 4; size++) {

        uint8_t *buffer = malloc(size + 1);
        testrun(buffer);
        memset(buffer, 0xee, size + 1);

        uint8_t *ptr = buffer;
        size_t length = size;

        testrun(!ov_file_write_32(&ptr, &length, 0x11223344));
        testrun(ptr == buffer);
        testrun(size == length);
        testrun(0xee == buffer[0]);
        free(buffer);
    }

    for (size_t size = 0; size < 2; size++) {

        uint8_t *buffer = malloc(size + 1);
        testrun(buffer);

        uint8_t *ptr = buffer;
        size_t length = size;

        testrun(!ov_file_write_16(&ptr, &length, 0x1122));
        testrun(ptr == buffer);
        testrun(size == length);
        free(buffer);
    }

    // not aligned, and exactly to the end
    uint8_t *buffer = malloc(7);
    testrun(buffer);

    uint8_t *ptr = buffer + 1;
    size_t length = 6;

    testrun(ov_file_write_32(&ptr, &length, 0x11223344));
    testrun(ptr == buffer + 5);
    testrun(2 == length);
    testrun(ov_file_write_16(&ptr, &length, 0x5566));
    testrun(ptr == buffer + 7);
    testrun(0 == length);
    testrun(!ov_file_write_16(&ptr, &length, 0x5566));
    testrun(!ov_file_write_32(&ptr, &length, 0x5566));
    testrun(0 == length);

    uint32_t value32 = 0;
    uint16_t value16 = 0;
    memcpy(&value32, buffer + 1, 4);
    memcpy(&value16, buffer + 5, 2);
    testrun(0x11223344 == value32);
    testrun(0x5566 == value16);

    free(buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_special_files(void) {

    /* A FIFO without a writer: the check for read access and the read
     * opened it and waited for a writer, forever. */

    char fifo[] = "/tmp/ov_file_test_fifo_XXXXXX";
    int fd = mkstemp(fifo);
    testrun(-1 < fd);
    close(fd);
    testrun(0 == unlink(fifo));
    testrun(0 == mkfifo(fifo, 0600));

    testrun(0 == ov_file_read_check(fifo));
    testrun(0 == ov_file_read_check_get_bytes(fifo));

    uint8_t *buffer = NULL;
    size_t size = 0;
    size_t all = 0;

    // content is read by the size of a file, a FIFO has none
    testrun(OV_FILE_SUCCESS != ov_file_read(fifo, &buffer, &size));
    testrun(NULL == buffer);
    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(fifo, &buffer, &size, 0, 0, &all));
    testrun(NULL == buffer);

    testrun(0 == unlink(fifo));

    /* A device without space: the content goes to the buffer of the
     * stream first, the failure to write it shows at fclose. */

    if (0 == access("/dev/full", W_OK)) {

        testrun(OV_FILE_FAILURE ==
                ov_file_write("/dev/full", (uint8_t *)"abcd", 4, "w"));
    }

    // ... and a file which is written
    char path[] = "/tmp/ov_file_test_write_XXXXXX";
    fd = mkstemp(path);
    testrun(-1 < fd);
    close(fd);

    testrun(OV_FILE_SUCCESS ==
            ov_file_write(path, (uint8_t *)"abcd", 4, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_read(path, &buffer, &size));
    testrun(4 == size);
    testrun(0 == memcmp(buffer, "abcd", 4));
    free(buffer);
    buffer = NULL;

    // [from, to), 0 is up to the end
    testrun(OV_FILE_SUCCESS ==
            ov_file_read_partial(path, &buffer, &size, 1, 3, &all));
    testrun(2 == size);
    testrun(4 == all);
    testrun(0 == memcmp(buffer, "bc", 2));
    free(buffer);
    buffer = NULL;

    testrun(OV_FILE_SUCCESS !=
            ov_file_read_partial(path, &buffer, &size, 0, 0, NULL));
    testrun(NULL == buffer);

    testrun(0 == unlink(path));

    // no path to write to
    testrun(OV_FILE_FAILURE ==
            ov_file_write("/nonexistent_dir_ov/file", (uint8_t *)"a", 1, "w"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_unaligned_access(void) {

    /* Values at odd addresses, as in a packed file header: they must not
     * be read through a cast pointer (UBSan reports that). */

    uint8_t *block = malloc(16);
    testrun(block);

    for (size_t offset = 0; offset < 4; offset++) {

        uint8_t *ptr = block + offset;
        size_t length = 6;

        testrun(ov_file_write_16(&ptr, &length, 0x1234));
        testrun(ov_file_write_32(&ptr, &length, 0x56789abc));
        testrun(0 == length);
        testrun(ptr == block + offset + 6);

        ptr = block + offset;
        length = 6;

        uint16_t v16 = 0;
        uint32_t v32 = 0;

        testrun(ov_file_get_16(&v16, &ptr, &length, OV_FILE_RAW));
        testrun(0x1234 == v16);
        testrun(ov_file_get_32(&v32, &ptr, &length, OV_FILE_RAW));
        testrun(0x56789abc == v32);
        testrun(0 == length);

        // nothing left
        testrun(!ov_file_get_16(&v16, &ptr, &length, OV_FILE_RAW));
        length = 3;
        testrun(!ov_file_get_32(&v32, &ptr, &length, OV_FILE_RAW));
        testrun(3 == length);
    }

    free(block);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_file_read_max(void) {

    char path[] = "/tmp/ov_file_read_max_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 < fd);
    testrun(6 == write(fd, "abcdef", 6));
    close(fd);

    uint8_t *buffer = NULL;
    size_t size = 0;

    // exact max_bytes allowed (create mode)
    testrun(OV_FILE_SUCCESS == ov_file_read_max(path, &buffer, &size, 6));
    testrun(NULL != buffer);
    testrun(6 == size);
    testrun(0 == memcmp(buffer, "abcdef", 6));
    testrun(0 == buffer[6]);
    testrun(0 == buffer[7]);
    free(buffer);
    buffer = NULL;

    // exceeds max_bytes by 1
    size = 123;
    testrun(OV_FILE_FAILURE == ov_file_read_max(path, &buffer, &size, 5));
    testrun(NULL == buffer);
    testrun(123 == size);

    // fill mode: buffer too small (< filesize)
    uint8_t small[5];
    memset(small, 0xaa, sizeof(small));
    buffer = small;
    size = sizeof(small);
    testrun(OV_FILE_MEMORY_ERROR == ov_file_read_max(path, &buffer, &size, 0));
    testrun(small == buffer);
    testrun(sizeof(small) == size);
    testrun(0xaa == small[0]);

    // fill mode: sufficient buffer (>= filesize + 2), trailing bytes zeroed
    uint8_t exact[8];
    memset(exact, 0xaa, sizeof(exact));
    buffer = exact;
    size = sizeof(exact);
    testrun(OV_FILE_SUCCESS == ov_file_read_max(path, &buffer, &size, 0));
    testrun(exact == buffer);
    testrun(6 == size);
    testrun(0 == memcmp(exact, "abcdef", 6));
    testrun(0 == exact[6]);
    testrun(0 == exact[7]);

    // empty file
    testrun(0 == truncate(path, 0));
    buffer = NULL;
    size = 99;
    testrun(OV_FILE_SUCCESS == ov_file_read_max(path, &buffer, &size, 10));
    testrun(NULL != buffer);
    testrun(0 == size);
    testrun(0 == buffer[0]);
    free(buffer);

    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool has_content(const char *path, const char *content) {

    uint8_t *out = NULL;
    size_t len = 0;

    bool ok = (OV_FILE_SUCCESS == ov_file_read(path, &out, &len)) &&
              (strlen(content) == len) && (0 == memcmp(out, content, len));

    free(out);
    return ok;
}

static int test_ov_file_write_atomic(void) {

    char dir[] = "/tmp/ov_file_write_atomic_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[PATH_MAX] = {0};
    char other[PATH_MAX] = {0};
    char link_path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/file.json", dir);
    snprintf(other, sizeof(other), "%s/other", dir);
    snprintf(link_path, sizeof(link_path), "%s/link", dir);

    const uint8_t *text = (const uint8_t *)"new";

    testrun(OV_FILE_ERROR == ov_file_write_atomic(NULL, text, 3));
    testrun(OV_FILE_ERROR == ov_file_write_atomic("", text, 3));
    testrun(OV_FILE_ERROR == ov_file_write_atomic(path, NULL, 3));
    testrun(OV_FILE_ERROR == ov_file_write_atomic(path, text, 0));

    // a new file: 0644 minus the umask, as ov_file_write
    mode_t mask = umask(022);
    testrun(OV_FILE_SUCCESS == ov_file_write_atomic(path, text, 3));
    umask(mask);
    testrun(has_content(path, "new"));

    struct stat st = {0};
    testrun(0 == stat(path, &st));
    testrun(0644 == (st.st_mode & 07777));
    ino_t first = st.st_ino;

    // replaced: another file, it keeps its mode (even under permissive umask)
    testrun(0 == chmod(path, 0600));
    mask = umask(0);
    testrun(OV_FILE_SUCCESS ==
            ov_file_write_atomic(path, (const uint8_t *)"newer", 5));
    umask(mask);
    testrun(has_content(path, "newer"));
    testrun(0 == stat(path, &st));
    testrun(0600 == (st.st_mode & 07777));
    testrun(first != st.st_ino);

    // replaced: non-0600 mode restored even under restrictive umask
    ino_t second = st.st_ino;
    testrun(0 == chmod(path, 0640));
    mask = umask(077);
    testrun(OV_FILE_SUCCESS ==
            ov_file_write_atomic(path, (const uint8_t *)"group", 5));
    umask(mask);
    testrun(has_content(path, "group"));
    testrun(0 == stat(path, &st));
    testrun(0640 == (st.st_mode & 07777));
    testrun(second != st.st_ino);
    testrun(0 == chmod(path, 0600));

    // nothing left next to it
    DIR *d = opendir(dir);
    testrun(d);
    size_t entries = 0;
    struct dirent *e = NULL;
    while (NULL != (e = readdir(d)))
        if ('.' != e->d_name[0])
            ++entries;
    closedir(d);
    testrun(1 == entries);

    // a symbolic link is neither followed nor replaced
    testrun(OV_FILE_SUCCESS == ov_file_write(other, text, 3, "w"));
    testrun(0 == symlink(other, link_path));
    testrun(OV_FILE_FAILURE ==
            ov_file_write_atomic(link_path, (const uint8_t *)"over", 4));
    testrun(has_content(other, "new"));
    testrun(0 == lstat(link_path, &st));
    testrun(S_ISLNK(st.st_mode));
    testrun(0 == unlink(link_path));

    // a file of more links is written in place, for each link
    testrun(0 == link(other, link_path));
    testrun(OV_FILE_SUCCESS ==
            ov_file_write_atomic(link_path, (const uint8_t *)"both", 4));
    testrun(has_content(other, "both"));
    testrun(0 == unlink(link_path));

    // a directory which is not writable: in place, if the file is
    if (0 != geteuid()) {
        testrun(0 == chmod(dir, 0500));
        testrun(OV_FILE_SUCCESS ==
                ov_file_write_atomic(path, (const uint8_t *)"inplace", 7));
        testrun(0 == chmod(dir, 0700));
        testrun(has_content(path, "inplace"));
    }

    // no directory
    snprintf(other, sizeof(other), "%s/none/file", dir);
    testrun(OV_FILE_SUCCESS != ov_file_write_atomic(other, text, 3));

    snprintf(other, sizeof(other), "%s/other", dir);
    testrun(0 == unlink(other));
    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_file", test_ov_file_read_partial, test_ov_file_exists,
            test_ov_file_write, test_ov_file_write_atomic,
            test_ov_file_read, test_ov_file_read_max,
            test_ov_file_read_check_bytes,
            test_ov_file_get_16, test_ov_file_get_32, test_ov_file_write_16,
            test_ov_file_write_32, check_write_bounds,
            check_special_files, check_unaligned_access);

/*----------------------------------------------------------------------------*/
