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
        @file           ov_peer_login_test.c
        @author         Markus Töpfer
        @date           2026-12-18

        The check of the password itself. The login over connections is tested
        in ov_app_peer_test.c.

        ------------------------------------------------------------------------
*/
#include "ov_peer_login.c"

#include <ov_test/ov_test.h>

#include <stdio.h>

#define PASSWORD_FILE "/tmp/ov_peer_login_test_password"

static bool write_password(const char *text) {

    FILE *file = fopen(PASSWORD_FILE, "w");
    if (!file) return false;
    bool ok = (EOF != fputs(text, file));
    ok = (0 == fclose(file)) && ok;
    return ok && (0 == chmod(PASSWORD_FILE, 0600));
}

/*----------------------------------------------------------------------------*/

int test_equal_in_constant_time(void) {

    testrun(equal_in_constant_time("secret", 6, "secret", 6));
    testrun(equal_in_constant_time("", 0, "", 0));

    testrun(!equal_in_constant_time("secret", 6, "secreT", 6));
    testrun(!equal_in_constant_time("secret", 6, "secret", 5));
    testrun(!equal_in_constant_time("secre", 5, "secret", 6));
    testrun(!equal_in_constant_time("secret", 6, "", 0));

    // the length counts, not a terminating zero
    testrun(!equal_in_constant_time("secret\0", 7, "secret", 6));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_check_password(void) {

    ov_peer_login *login = ov_peer_login_create(PASSWORD_FILE, "tests");
    testrun(login);

    testrun(write_password("secret\n"));

    testrun(0 == check_password(login, "secret"));

    testrun(OV_ERROR_CODE_AUTH == check_password(login, NULL));
    testrun(OV_ERROR_CODE_AUTH == check_password(login, ""));
    testrun(OV_ERROR_CODE_AUTH == check_password(login, "secre"));
    testrun(OV_ERROR_CODE_AUTH == check_password(login, "secrets"));
    testrun(OV_ERROR_CODE_AUTH == check_password(login, "Secret"));
    testrun(OV_ERROR_CODE_AUTH == check_password(login, "secret\n"));

    // no password in the file: nobody gets in, not even without one
    testrun(write_password("\n"));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == check_password(login, ""));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == check_password(login, NULL));

    unlink(PASSWORD_FILE);
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == check_password(login, "secret"));

    testrun(NULL == ov_peer_login_free(login));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_equal_in_constant_time);
    testrun_test(test_check_password);

    return testrun_counter;
}

testrun_run(all_tests);
