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
        @file           ov_getopt_test.c

        @date           2026-12-10

        Unit tests of ov_getopt.c

        ------------------------------------------------------------------------
*/

#include "../include/testrun.h"
#include "ov_getopt.c"

/*----------------------------------------------------------------------------*/

#define MAX_OPTS 10

struct parsed {

    size_t num;
    int opts[MAX_OPTS];
    char const *args[MAX_OPTS];

    /* index of the first argument which is no option */
    int first_non_option;
};

/*----------------------------------------------------------------------------*/

static int count_args(char *const *argv) {

    int argc = 0;

    while (0 != argv[argc]) {
        ++argc;
    }

    return argc;
}

/*----------------------------------------------------------------------------*/

/**
 * Parses without resetting anything: just as a program would do it.
 */
static struct parsed parse(char *const *argv, char const *optstring) {

    struct parsed parsed = {0};

    int argc = count_args(argv);
    int c = 0;

    // no messages on unknown options
    opterr = 0;

    while (-1 != (c = getopt(argc, argv, optstring))) {

        if (MAX_OPTS <= parsed.num) {
            break;
        }

        parsed.opts[parsed.num] = c;
        parsed.args[parsed.num] = (0 != strchr("?:", c)) ? 0 : optarg;
        ++parsed.num;
    }

    parsed.first_non_option = optind;

    return parsed;
}

/*----------------------------------------------------------------------------*/

static bool has_arg(struct parsed parsed, size_t i, char const *arg) {

    if (i >= parsed.num) {
        return false;
    }

    if ((0 == arg) || (0 == parsed.args[i])) {
        return arg == parsed.args[i];
    }

    return 0 == strcmp(arg, parsed.args[i]);
}

/*----------------------------------------------------------------------------*/

int test_ov_reset_getopt(void) {

    char *argv_1[] = {"prog", "-a", "-b", "value", "rest", 0};
    char *argv_2[] = {"other", "-b", "second", "-a", "-a", "one", "two", 0};
    char *argv_3[] = {"third", 0};
    char *argv_4[] = {"fourth", "-x", "-a", 0};

    // The state getopt starts with

    ov_reset_getopt();

#if OV_ARCH == OV_LINUX
    testrun(0 == optind);
#elif OV_ARCH == OV_MACOS
    testrun(1 == optind);
    testrun(1 == optreset);
#endif

    // Resetting before the very first use does no harm

    struct parsed parsed = parse(argv_1, "ab:");

    testrun(2 == parsed.num);
    testrun('a' == parsed.opts[0]);
    testrun(has_arg(parsed, 0, 0));
    testrun('b' == parsed.opts[1]);
    testrun(has_arg(parsed, 1, "value"));
    testrun(4 == parsed.first_non_option);
    testrun(0 == strcmp("rest", argv_1[parsed.first_non_option]));

    // Without reset getopt goes on where it stopped: nothing is found

    parsed = parse(argv_1, "ab:");
    testrun(0 == parsed.num);

    // After reset the same arguments are parsed again, with the same result

    ov_reset_getopt();
    parsed = parse(argv_1, "ab:");

    testrun(2 == parsed.num);
    testrun('a' == parsed.opts[0]);
    testrun(has_arg(parsed, 0, 0));
    testrun('b' == parsed.opts[1]);
    testrun(has_arg(parsed, 1, "value"));
    testrun(4 == parsed.first_non_option);

    // Other arguments

    ov_reset_getopt();
    parsed = parse(argv_2, "ab:");

    testrun(3 == parsed.num);
    testrun('b' == parsed.opts[0]);
    testrun(has_arg(parsed, 0, "second"));
    testrun('a' == parsed.opts[1]);
    testrun(has_arg(parsed, 1, 0));
    testrun('a' == parsed.opts[2]);
    testrun(has_arg(parsed, 2, 0));
    testrun(5 == parsed.first_non_option);
    testrun(0 == strcmp("one", argv_2[parsed.first_non_option]));

    // No arguments at all

    ov_reset_getopt();
    parsed = parse(argv_3, "ab:");

    testrun(0 == parsed.num);
    testrun(1 == parsed.first_non_option);

    // Reset while an argument is parsed half way: "-ab value"

    char *argv_5[] = {"fifth", "-ab", "value", 0};

    ov_reset_getopt();
    opterr = 0;
    testrun('a' == getopt(3, argv_5, "ab:"));

    ov_reset_getopt();
    parsed = parse(argv_5, "ab:");

    testrun(2 == parsed.num);
    testrun('a' == parsed.opts[0]);
    testrun('b' == parsed.opts[1]);
    testrun(has_arg(parsed, 1, "value"));
    testrun(3 == parsed.first_non_option);

    // Unknown option, then a known one

    ov_reset_getopt();
    parsed = parse(argv_4, "ab:");

    testrun(2 == parsed.num);
    testrun('?' == parsed.opts[0]);
    testrun('a' == parsed.opts[1]);
    testrun(3 == parsed.first_non_option);

    // Several resets in a row are as good as one

    ov_reset_getopt();
    ov_reset_getopt();
    ov_reset_getopt();
    parsed = parse(argv_1, "ab:");

    testrun(2 == parsed.num);
    testrun('a' == parsed.opts[0]);
    testrun('b' == parsed.opts[1]);
    testrun(has_arg(parsed, 1, "value"));
    testrun(4 == parsed.first_non_option);

    ov_reset_getopt();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_getopt", test_ov_reset_getopt);

/*----------------------------------------------------------------------------*/
