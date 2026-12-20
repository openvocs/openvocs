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
        @file           ov_domain_config_verify.c
        @author         Markus Töpfer

        @date           2021-11-04


        ------------------------------------------------------------------------
*/
#include <ov_net/ov_config.h>
#include <ov_io/ov_domain.h>

int main(int argc, char **argv) {

    ov_value *config = NULL;

    const char *path = ov_config_path_from_command_line(argc, argv);

    // -v: the version was all that was asked for (exited with 1)
    if (path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    // printed as path, e.g. "Failed to load JSON from <invalid command line>"
    if (path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!path) {

        // printed NULL with %s
        fprintf(stdout, "NO path given with -c\n");
        goto error;
    }

    config = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    if (!config) {

        fprintf(stdout, "Failed to load JSON from %s\n", path);
        goto error;
    }

    char *str = ov_value_json_encode(config);
    fprintf(stdout, "Checking config %s\n", str);
    str = ov_data_pointer_free(str);

    ov_domain_config domain_config = ov_domain_config_from_value(config);

    if (!ov_domain_config_verify(&domain_config)) {

        fprintf(stdout, "NOK domain config invalid at %s\n", path);
        goto error;

    } else {

        fprintf(stdout, "OK domain config valid at %s\n", path);
    }

    config = ov_value_free(config);
    return EXIT_SUCCESS;
error:
    config = ov_value_free(config);
    return EXIT_FAILURE;
}
