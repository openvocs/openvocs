/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_timestamp.c
        @author         Töpfer, Markus

        @date           2026-05-23


        ------------------------------------------------------------------------
*/

#include <ov_base/ov_data_function.h>
#include <ov_base/ov_time.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    /* Arguments were ignored: a typo or -h printed a timestamp */

    if (argc > 1) {

        bool help =
            (0 == strcmp(argv[1], "-h")) || (0 == strcmp(argv[1], "--help"));

        fprintf(help ? stdout : stderr,
                "Usage: %s\n\n"
                "    Prints the current time as timestamp\n",
                argv[0]);

        return help && (2 == argc) ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    char *t = ov_timestamp(false);

    // printf of a NULL string, and success
    if (0 == t) {
        fprintf(stderr, "Could not create a timestamp\n");
        return EXIT_FAILURE;
    }

    fprintf(stdout, "%s\n", t);
    t = ov_data_pointer_free(t);

    if (0 != fflush(stdout)) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
