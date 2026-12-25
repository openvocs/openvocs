/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_password.c
        @author         Markus Töpfer

        @date           2022-01-03


        ------------------------------------------------------------------------
*/
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_convert.h>
#include <ov_auth/ov_password.h>

#include <getopt.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static void print_usage(void) {

    fprintf(stdout, "\n");
    fprintf(
        stdout,
        "Generate a salted password hash with either of PBKDF2 or scrypt\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "USAGE              [OPTIONS]... [PASSWORD]\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "               -w,     --workfactor    scrypt workfactor "
                    "(power of 2) or PBKDF2 iterations\n");
    fprintf(stdout,
            "               -b,     --blocksize     scrypt blocksize to use\n");
    fprintf(stdout,
            "               -p,     --parallel      scrypt parallel to use\n");
    fprintf(stdout, "               -l,     --length        length of hash and "
                    "salt in bytes\n");
    fprintf(stdout, "               -h,     --help          print this help\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "\n");
    fprintf(stdout,
            "This tool generates a salted password hash with scrypt, \n"
            "whenever blocksize or parallel is set, or defaults to PBKDF2.\n"
            "\n"
            "Without PASSWORD the password is read from the first line of\n"
            "stdin. This keeps it out of the process list, e.g.\n"
            "\n"
            "       ov_password < file_with_password\n");

    return;
}

/*----------------------------------------------------------------------------*/

typedef enum { INPUT_ERROR = 0, INPUT_OK, INPUT_HELP } input_result;

/*----------------------------------------------------------------------------*/

static bool option_number(const char *name, const char *arg, uint64_t max,
                          uint64_t *out) {

    /* A value which is no number, or out of range, was ignored before and
     * the default used without telling anybody. */

    uint64_t nbr = 0;

    if (!arg || !ov_convert_string_to_uint64(arg, strlen(arg), &nbr) ||
        (nbr > max)) {

        fprintf(stderr, "invalid value for %s: '%s'\n", name, arg ? arg : "");
        return false;
    }

    *out = nbr;
    return true;
}

/*----------------------------------------------------------------------------*/

static input_result read_user_input(int argc, char *argv[],
                                    ov_password_hash_parameter *params,
                                    char **password, size_t *length) {

    int c = 0;
    int option_index = 0;
    uint64_t nbr = 0;

    size_t len = 0;

    /* parsing again (e.g. in tests) needs a reset of getopt */
    optind = 0;

    while (1) {

        static struct option long_options[] = {

            /* These options don’t set a flag.
               We distinguish them by their indices. */
            {"parallel", required_argument, 0, 'p'},
            {"workfactor", required_argument, 0, 'w'},
            {"blocksize", required_argument, 0, 'b'},
            {"length", required_argument, 0, 'l'},
            {"help", no_argument, 0, 'h'},
            {0, 0, 0, 0}};

        /* getopt_long stores the option index here. */

        c = getopt_long(argc, argv, "p:w:b:l:h", long_options, &option_index);

        /* Detect the end of the options. */
        if (c == -1)
            break;

        switch (c) {

        case 'h':
            print_usage();
            return INPUT_HELP;

        case 'p':
            if (!option_number("parallel", optarg, UINT16_MAX, &nbr))
                goto error;
            params->parallel = (uint16_t)nbr;
            break;

        case 'l':
            if (!option_number("length", optarg, UINT16_MAX, &nbr))
                goto error;
            len = nbr;
            break;

        case 'w':
            if (!option_number("workfactor", optarg, UINT32_MAX, &nbr))
                goto error;
            params->workfactor = (uint32_t)nbr;
            break;

        case 'b':
            if (!option_number("blocksize", optarg, UINT16_MAX, &nbr))
                goto error;
            params->blocksize = (uint16_t)nbr;
            break;

        default:
            // getopt said what it did not understand
            goto error;
        }
    }

    if (optind < argc) {
        *password = argv[optind++];
    }

    // e.g. a password with a blank, but without quotes
    if (optind < argc) {
        fprintf(stderr, "unexpected argument '%s'\n", argv[optind]);
        goto error;
    }

    *length = len;

    return INPUT_OK;
error:
    fprintf(stderr, "use -h for help\n");
    return INPUT_ERROR;
}

/*----------------------------------------------------------------------------*/

static char *read_password(FILE *in) {

    /* The first line of in, without line end. Not echoed on a terminal. */

    char *line = NULL;
    size_t size = 0;

    struct termios old = {0};
    bool terminal = isatty(fileno(in)) && (0 == tcgetattr(fileno(in), &old));

    if (terminal) {

        struct termios silent = old;
        silent.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(fileno(in), TCSAFLUSH, &silent);
        fprintf(stderr, "password: ");
    }

    ssize_t got = getline(&line, &size, in);

    if (terminal) {
        tcsetattr(fileno(in), TCSAFLUSH, &old);
        fprintf(stderr, "\n");
    }

    if (got < 0)
        goto error;

    while ((got > 0) && (('\n' == line[got - 1]) || ('\r' == line[got - 1]))) {
        line[--got] = 0;
    }

    // a zero byte would cut the password short without notice
    if ((size_t)got != strlen(line))
        goto error;

    return line;
error:
    if (line) {
        ov_arch_explicit_bzero(line, size);
        free(line);
    }
    return NULL;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char *argv[]) {

    ov_password_hash_parameter params = {0};
    char *password = NULL;
    char *password_read = NULL;
    char *encryption = "PBKDF2";
    size_t length = 0;

    ov_value *hashed = NULL;
    char *str = NULL;

    switch (read_user_input(argc, argv, &params, &password, &length)) {

    case INPUT_HELP:
        return EXIT_SUCCESS;

    case INPUT_OK:
        break;

    default:
        goto error;
    }

    if (!password) {

        password_read = read_password(stdin);
        password = password_read;

        if (!password) {
            fprintf(stderr, "no password given, none read from stdin\n");
            goto error;
        }
    }

    /* It stayed within the arguments, for whoever lists the processes of the
     * host, while it was hashed */
    if (!password_read) {

        password_read = strdup(password);
        ov_arch_explicit_bzero(password, strlen(password));
        password = password_read;

        if (!password) goto error;
    }

    if (0 == password[0]) {
        fprintf(stderr, "empty password refused\n");
        goto error;
    }

    // as ov_password_hash decides
    if ((0 != params.blocksize) || (0 != params.parallel))
        encryption = "scrypt";

    fprintf(stdout,
            "... using %s encryption\n"
            "    parallel   : %" PRIu16 "\n"
            "    workfactor : %" PRIu32 "\n"
            "    blocksize  : %" PRIu16 "\n",
            encryption, params.parallel, params.workfactor, params.blocksize);

    hashed = ov_password_hash(password, params, length);
    str = ov_value_json_encode(hashed);

    if (!str) {
        fprintf(stderr, "failed to hash the password - invalid parameters?\n");
        goto error;
    }

    fprintf(stdout, "\nsalted password:\n%s\n", str);
    str = ov_data_pointer_free(str);
    hashed = ov_value_free(hashed);

    if (password_read) {
        ov_arch_explicit_bzero(password_read, strlen(password_read));
        free(password_read);
    }

    return EXIT_SUCCESS;
error:
    ov_value_free(hashed);
    if (password_read) {
        ov_arch_explicit_bzero(password_read, strlen(password_read));
        free(password_read);
    }
    return EXIT_FAILURE;
}
