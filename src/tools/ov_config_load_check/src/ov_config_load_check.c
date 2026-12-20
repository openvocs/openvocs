/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_config_load_check.c
        @author         Markus Töpfer

        @date           2020-03-15

        Simple tool to read and dump some config to verify the
        ov_config args to JSON functions.

        EXAMPLE RUN:

        (1) Path with a valid file (JSON, TOML, else YAML: see ov_config_load)

        ./build/test/ov_config_load_check/ov_config_load_check -c \
        build/testov_base/resources/JSON/json.ok1

        (2) Path with something else

        ./build/test/ov_config_load_check/ov_config_load_check -c \
        build/test/ov_base/resources/dump_hex

        (3) Print version

        ./build/test/ov_config_load_check/ov_config_load_check -v

        ------------------------------------------------------------------------
*/

#include <ov_net/ov_config.h>

int main(int argc, char *argv[]) {

    const char *path = ov_config_path_from_command_line(argc, argv);

    // -v: the version was all that was asked for (exited with 1)
    if (path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    if (path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!path) {
        fprintf(stderr, "usage: %s -c <config file> [-v]\n", argv[0]);
        goto error;
    }

    ov_value *value = ov_config_load(path);

    if (!value) {
        fprintf(stderr, "NOK %s is no (readable) config\n", path);
        goto error;
    }

    char *string = ov_value_json_encode(value);
    fprintf(stdout, "CONFIG DUMP\n%s\n", string ? string : "");

    string = ov_data_pointer_free(string);
    value = ov_value_free(value);

    return EXIT_SUCCESS;
error:
    return EXIT_FAILURE;
}