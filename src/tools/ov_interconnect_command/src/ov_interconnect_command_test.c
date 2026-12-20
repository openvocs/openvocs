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
        @file           ov_interconnect_command_test.c
        @author         Töpfer, Markus

        @date           2026-12-05


        ------------------------------------------------------------------------
*/

#define main ov_interconnect_command_main
#include "ov_interconnect_command.c"
#undef main

#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static char path[] = "/tmp/ov_interconnect_command_test_XXXXXX";

static bool write_file(const char *content, size_t length) {

    FILE *file = fopen(path, "w");
    if (!file)
        return false;

    bool ok = (length == fwrite(content, 1, length, file));
    fclose(file);
    return ok;
}

/*----------------------------------------------------------------------------*/

struct input {

    char *host;
    uint16_t port;
    char *password;
    char *loop1;
    char *loop2;
    char *on;
};

static input parse(struct input *in, int argc, char *argv[]) {

    // getopt starts all over again
    optind = 0;
    opterr = 0;

    return read_user_input(argc, argv, &in->host, &in->port, &in->password,
                           &in->loop1, &in->loop2, &in->on);
}

/*----------------------------------------------------------------------------*/

static void input_clear(struct input *in) {

    in->host = ov_data_pointer_free(in->host);
    in->password = password_free(in->password);
    in->loop1 = ov_data_pointer_free(in->loop1);
    in->loop2 = ov_data_pointer_free(in->loop2);
    in->on = ov_data_pointer_free(in->on);
    in->port = 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_read_password(void) {

    strcpy(path, "/tmp/ov_interconnect_command_test_XXXXXX");
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);

    char *pass = NULL;

    testrun(!read_password(NULL));
    testrun(!read_password(""));
    testrun(!read_password("/tmp/ov_interconnect_command_test_not_there"));

    testrun(write_file("secret\n", 7));
    pass = read_password(path);
    testrun(pass);
    testrun(0 == strcmp(pass, "secret"));
    pass = password_free(pass);

    testrun(write_file("secret\r\nsecond line\n", 20));
    pass = read_password(path);
    testrun(pass);
    testrun(0 == strcmp(pass, "secret"));
    pass = password_free(pass);

    testrun(write_file("secret", 6));
    pass = read_password(path);
    testrun(pass);
    testrun(0 == strcmp(pass, "secret"));
    pass = password_free(pass);

    // empty
    testrun(write_file("", 0));
    testrun(!read_password(path));
    testrun(write_file("\n", 1));
    testrun(!read_password(path));

    // too long for the interconnect
    char buffer[400] = {0};
    memset(buffer, 'a', PASSWORD_MAX);
    testrun(write_file(buffer, PASSWORD_MAX));
    pass = read_password(path);
    testrun(pass);
    testrun(PASSWORD_MAX == strlen(pass));
    pass = password_free(pass);

    memset(buffer, 'a', PASSWORD_MAX + 1);
    testrun(write_file(buffer, PASSWORD_MAX + 1));
    testrun(!read_password(path));

    memset(buffer, 'a', 399);
    testrun(write_file(buffer, 399));
    testrun(!read_password(path));

    unlink(path);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_read_user_input(void) {

    struct input in = {0};

    char *help[] = {"x", "-h", NULL};
    testrun(INPUT_HELP == parse(&in, 2, help));
    input_clear(&in);

    char *unknown[] = {"x", "-X", NULL};
    testrun(INPUT_INVALID == parse(&in, 2, unknown));
    input_clear(&in);

    // the port was ignored: 0
    char *port[] = {"x", "-p", "70000", NULL};
    testrun(INPUT_INVALID == parse(&in, 3, port));
    input_clear(&in);

    char *port_text[] = {"x", "-p", "abc", NULL};
    testrun(INPUT_INVALID == parse(&in, 3, port_text));
    input_clear(&in);

    char *port_zero[] = {"x", "-p", "0", NULL};
    testrun(INPUT_INVALID == parse(&in, 3, port_zero));
    input_clear(&in);

    // anything but on was off
    char *on[] = {"x", "-o", "yes", NULL};
    testrun(INPUT_INVALID == parse(&in, 3, on));
    input_clear(&in);

    char *extra[] = {"x", "-p", "1", "secret", NULL};
    testrun(INPUT_INVALID == parse(&in, 4, extra));
    input_clear(&in);

    // the password is wiped from the arguments
    char secret[] = "secret";
    char *all[] = {"x",  "-i", "127.0.0.1", "-p", "1234", "-x",  secret,
                   "-a", "A",  "-b",        "B",  "-o",   "off", NULL};
    testrun(INPUT_OK == parse(&in, 13, all));
    testrun(0 == strcmp(in.host, "127.0.0.1"));
    testrun(1234 == in.port);
    testrun(0 == strcmp(in.password, "secret"));
    testrun(0 == secret[0]);
    testrun(0 == strcmp(in.loop1, "A"));
    testrun(0 == strcmp(in.loop2, "B"));
    testrun(0 == strcmp(in.on, "off"));
    input_clear(&in);

    // given twice (was leaked)
    char *twice[] = {"x", "-i", "a", "-i", "b", "-a", "A", "-a", "C", NULL};
    testrun(INPUT_OK == parse(&in, 9, twice));
    testrun(0 == strcmp(in.host, "b"));
    testrun(0 == strcmp(in.loop1, "C"));
    input_clear(&in);

    // ov_string_dup failed above 254 characters, the option was missing
    char loop[400] = {0};
    memset(loop, 'l', sizeof(loop) - 1);
    char *long_loop[] = {"x", "-a", loop, NULL};
    testrun(INPUT_OK == parse(&in, 3, long_loop));
    testrun(0 == strcmp(in.loop1, loop));
    input_clear(&in);

    // password from a file
    strcpy(path, "/tmp/ov_interconnect_command_test_XXXXXX");
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);
    testrun(write_file("from file\n", 10));

    char *file[] = {"x", "-f", path, NULL};
    testrun(INPUT_OK == parse(&in, 3, file));
    testrun(0 == strcmp(in.password, "from file"));
    input_clear(&in);

    char *long_file[] = {"x", "--pass-file", path, NULL};
    testrun(INPUT_OK == parse(&in, 3, long_file));
    testrun(0 == strcmp(in.password, "from file"));
    input_clear(&in);

    char secret2[] = "secret";
    char *both[] = {"x", "-f", path, "-x", secret2, NULL};
    testrun(INPUT_INVALID == parse(&in, 5, both));
    input_clear(&in);

    unlink(path);

    char *missing[] = {"x", "-f", path, NULL};
    testrun(INPUT_INVALID == parse(&in, 3, missing));
    input_clear(&in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_main(void) {

    char *help[] = {"x", "-h", NULL};
    optind = 0;
    testrun(EXIT_SUCCESS == ov_interconnect_command_main(2, help));

    char *missing[] = {"x", "-i", "127.0.0.1", NULL};
    optind = 0;
    testrun(EXIT_FAILURE == ov_interconnect_command_main(3, missing));

    char host[OV_HOST_NAME_MAX + 10] = {0};
    memset(host, 'a', sizeof(host) - 1);
    char secret[] = "secret";
    char *long_host[] = {"x",  "-i", host, "-p", "1234", "-x", secret,
                         "-a", "A",  "-b", "B",  "-o",   "on", NULL};
    optind = 0;
    testrun(EXIT_FAILURE == ov_interconnect_command_main(13, long_host));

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
    testrun_test(test_read_password);
    testrun_test(test_read_user_input);
    testrun_test(test_main);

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
