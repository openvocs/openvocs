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
        @file           ov_password_test.c

        Tests of the command line parsing of the tool ov_password.

        ------------------------------------------------------------------------
*/

#define main ov_password_main
#include "ov_password.c"
#undef main

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static input_result parse(char **argv, ov_password_hash_parameter *params,
                          char **password, size_t *length) {

    int argc = 0;
    while (argv[argc])
        argc++;

    *params = (ov_password_hash_parameter){0};
    *password = NULL;
    *length = 0;

    return read_user_input(argc, argv, params, password, length);
}

/*----------------------------------------------------------------------------*/

int check_read_user_input(void) {

    ov_password_hash_parameter params = {0};
    char *password = NULL;
    size_t length = 0;

    char *plain[] = {"ov_password", "secret", NULL};
    testrun(INPUT_OK == parse(plain, &params, &password, &length));
    testrun(0 == strcmp(password, "secret"));
    testrun(0 == params.workfactor);
    testrun(0 == length);

    // no password: read from stdin later
    char *none[] = {"ov_password", NULL};
    testrun(INPUT_OK == parse(none, &params, &password, &length));
    testrun(NULL == password);

    char *opts[] = {"ov_password", "-w", "1024", "-b", "8", "-p",
                    "2",           "-l", "32",   "pw", NULL};
    testrun(INPUT_OK == parse(opts, &params, &password, &length));
    testrun(1024 == params.workfactor);
    testrun(8 == params.blocksize);
    testrun(2 == params.parallel);
    testrun(32 == length);
    testrun(0 == strcmp(password, "pw"));

    // help is no error
    char *help[] = {"ov_password", "-h", NULL};
    testrun(INPUT_HELP == parse(help, &params, &password, &length));

    // values which are no numbers or out of range were taken as 0
    char *nan[] = {"ov_password", "-w", "abc", "pw", NULL};
    testrun(INPUT_ERROR == parse(nan, &params, &password, &length));

    char *range[] = {"ov_password", "-b", "65536", "pw", NULL};
    testrun(INPUT_ERROR == parse(range, &params, &password, &length));

    char *neg[] = {"ov_password", "-p", "-1", "pw", NULL};
    testrun(INPUT_ERROR == parse(neg, &params, &password, &length));

    char *unknown[] = {"ov_password", "-x", "pw", NULL};
    testrun(INPUT_ERROR == parse(unknown, &params, &password, &length));

    // a password with a blank without quotes was cut at the blank
    char *two[] = {"ov_password", "two", "words", NULL};
    testrun(INPUT_ERROR == parse(two, &params, &password, &length));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *read_from(const char *content, size_t len) {

    FILE *f = tmpfile();
    if (!f)
        return NULL;

    fwrite(content, 1, len, f);
    rewind(f);
    char *out = read_password(f);
    fclose(f);
    return out;
}

/*----------------------------------------------------------------------------*/

int check_read_password(void) {

    char *pw = read_from("secret\n", 7);
    testrun(pw);
    testrun(0 == strcmp(pw, "secret"));
    free(pw);

    pw = read_from("se cret\r\nsecond line\n", 21);
    testrun(pw);
    testrun(0 == strcmp(pw, "se cret"));
    free(pw);

    pw = read_from("no newline", 10);
    testrun(pw);
    testrun(0 == strcmp(pw, "no newline"));
    free(pw);

    // empty input
    testrun(NULL == read_from("", 0));

    // a zero byte would cut the password
    testrun(NULL == read_from("ab\0cd\n", 6));

    // an empty line is read (and refused by main)
    pw = read_from("\n", 1);
    testrun(pw);
    testrun(0 == pw[0]);
    free(pw);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(check_read_user_input);
    testrun_test(check_read_password);

    return testrun_counter;
}

testrun_run(all_tests);
