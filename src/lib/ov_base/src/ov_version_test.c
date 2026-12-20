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
        @file           ov_version_test.c

        @date           2026-12-10

        Unit tests of ov_version.c and the header-only part of ov_version.h

        ------------------------------------------------------------------------
*/

#include "ov_version.c"
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

#define INFO_CAPACITY sizeof(g_additional_info)

/*----------------------------------------------------------------------------*/

static int test_ov_version(void) {

    testrun(0 != ov_version());
    testrun(0 == strcmp(OV_VERSION, ov_version()));
    testrun(0 < strlen(ov_version()));

    // always the same
    testrun(0 == strcmp(ov_version(), ov_version()));

    // major.minor.patch
    unsigned major = 0;
    unsigned minor = 0;
    unsigned patch = 0;

    testrun(3 == sscanf(ov_version(), "%u.%u.%u", &major, &minor, &patch));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_version_build_id(void) {

    testrun(0 != ov_version_build_id());
    testrun(0 == strcmp(OV_VERSION_BUILD_ID, ov_version_build_id()));
    testrun(0 == strcmp(ov_version_build_id(), ov_version_build_id()));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_version_build_date(void) {

    testrun(0 != ov_version_build_date());
    testrun(0 == strcmp(OV_VERSION_BUILD_DATE, ov_version_build_date()));
    testrun(0 == strcmp(ov_version_build_date(), ov_version_build_date()));
    testrun(0 < strlen(ov_version_build_date()));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_version_additional_info(void) {

    // Nothing set: empty, but never 0

    char const *info = ov_version_additional_info();

    testrun(0 != info);
    testrun(0 == info[0]);

    // The pointer stays the same, whatever is set

    testrun(ov_version_set_additional_info("abc"));
    testrun(info == ov_version_additional_info());
    testrun(0 == strcmp("abc", info));

    testrun(ov_version_set_additional_info(""));
    testrun(info == ov_version_additional_info());
    testrun(0 == info[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_version_set_additional_info(void) {

    // No info: refused, nothing changed

    testrun(!ov_version_set_additional_info(0));
    testrun(0 == strcmp("", ov_version_additional_info()));

    testrun(ov_version_set_additional_info("first"));
    testrun(0 == strcmp("first", ov_version_additional_info()));

    testrun(!ov_version_set_additional_info(0));
    testrun(0 == strcmp("first", ov_version_additional_info()));

    // The info is copied

    char buffer[] = "second info\nwith 2 lines";

    testrun(ov_version_set_additional_info(buffer));
    testrun(buffer != ov_version_additional_info());
    testrun(0 == strcmp("second info\nwith 2 lines",
                        ov_version_additional_info()));

    memset(buffer, 'x', sizeof(buffer) - 1);
    testrun(0 == strcmp("second info\nwith 2 lines",
                        ov_version_additional_info()));

    // A shorter one replaces a longer one entirely

    testrun(ov_version_set_additional_info("2"));
    testrun(0 == strcmp("2", ov_version_additional_info()));

    // The longest info possible

    char longest[INFO_CAPACITY] = {0};
    memset(longest, 'l', sizeof(longest) - 1);

    testrun(INFO_CAPACITY - 1 == strlen(longest));
    testrun(ov_version_set_additional_info(longest));
    testrun(0 == strcmp(longest, ov_version_additional_info()));
    testrun(INFO_CAPACITY - 1 == strlen(ov_version_additional_info()));

    // One character more: refused, the old info stays

    char too_long[INFO_CAPACITY + 1] = {0};
    memset(too_long, 't', sizeof(too_long) - 1);

    testrun(INFO_CAPACITY == strlen(too_long));
    testrun(!ov_version_set_additional_info(too_long));
    testrun(0 == strcmp(longest, ov_version_additional_info()));

    // Far too long

    char *huge = calloc(1, 10 * INFO_CAPACITY + 1);
    testrun(0 != huge);
    memset(huge, 'h', 10 * INFO_CAPACITY);

    testrun(!ov_version_set_additional_info(huge));
    testrun(0 == strcmp(longest, ov_version_additional_info()));

    free(huge);

    // ... and something valid is still accepted afterwards

    testrun(ov_version_set_additional_info("after"));
    testrun(0 == strcmp("after", ov_version_additional_info()));

    // Removing the info

    testrun(ov_version_set_additional_info(""));
    testrun(0 == strcmp("", ov_version_additional_info()));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *print_version(void) {

    FILE *stream = tmpfile();

    if (0 == stream) {
        return 0;
    }

    OV_VERSION_PRINT(stream);

    long len = ftell(stream);
    char *printed = 0;

    if (0 <= len) {
        printed = calloc(1, (size_t)len + 1);
    }

    if (0 != printed) {

        rewind(stream);

        if ((size_t)len != fread(printed, 1, (size_t)len, stream)) {
            free(printed);
            printed = 0;
        }
    }

    fclose(stream);

    return printed;
}

/*----------------------------------------------------------------------------*/

static int test_OV_VERSION_PRINT(void) {

    testrun(ov_version_set_additional_info(""));

    char *printed = print_version();
    testrun(0 != printed);

    testrun(printed == strstr(printed, "\n" OV_COPYRIGHT));

    testrun(0 !=
            strstr(printed, "    build date : " OV_VERSION_BUILD_DATE "\n"));
    testrun(0 != strstr(printed, " build version : " OV_VERSION "\n"));
    testrun(0 != strstr(printed, "      build id : " OV_VERSION_BUILD_ID "\n"));
    testrun(0 !=
            strstr(printed, "     commit id : " OV_VERSION_COMMIT_ID "\n"));
    testrun(0 != strstr(printed, " Compiler      : " OV_VERSION_COMPILER "\n"));

    // what the functions return is what is printed
    testrun(0 != strstr(printed, ov_version()));
    testrun(0 != strstr(printed, ov_version_build_id()));
    testrun(0 != strstr(printed, ov_version_build_date()));

    testrun(0 == strstr(printed, "my additional info"));

    size_t len_without_info = strlen(printed);

    free(printed);
    printed = 0;

    // The additional info is printed as well, after the compiler

    testrun(ov_version_set_additional_info("my additional info"));

    printed = print_version();
    testrun(0 != printed);

    testrun(0 !=
            strstr(printed, " Compiler      : " OV_VERSION_COMPILER
                            "\nmy additional info\n"));

    testrun(len_without_info + strlen("my additional info") == strlen(printed));

    free(printed);
    printed = 0;

    testrun(ov_version_set_additional_info(""));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_version", test_ov_version, test_ov_version_build_id,
            test_ov_version_build_date, test_ov_version_additional_info,
            test_ov_version_set_additional_info, test_OV_VERSION_PRINT);

/*----------------------------------------------------------------------------*/
