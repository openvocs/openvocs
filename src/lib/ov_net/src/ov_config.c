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
        @file           ov_config.c
        @author         Markus Töpfer
        @author         Michael Beer

        @date           2020-03-11


        ------------------------------------------------------------------------
*/

#include "../include/ov_config.h"

#include "assert.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_getopt.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_constants.h>
#include <ov_base/ov_file.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_string.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <stdint.h>
#include <unistd.h>

const char *VERSION_REQUEST_ONLY = "VERSION_REQUEST_ONLY";
const char *OV_CONFIG_ARGS_INVALID = "<invalid command line>";

/*----------------------------------------------------------------------------*/

#define CONFIG_FILE_POSTFIX "_config.json"
#define APP_NAME_MAX_LEN 30

#define CONFIG_FILE_MAXLEN 255

char const *ov_config_default_config_file_for(char const *app_name) {

    /* One per thread: a call of another thread does not change the name
     * returned here */
    static _Thread_local char config_file[CONFIG_FILE_MAXLEN];

    OV_ASSERT(strlen(OV_DEFAULT_CONFIG_DIRECTORY) + 1 + APP_NAME_MAX_LEN +
                  strlen(CONFIG_FILE_POSTFIX) <=
              CONFIG_FILE_MAXLEN);

    if (0 == app_name)
        goto error;

    if (APP_NAME_MAX_LEN < strnlen(app_name, APP_NAME_MAX_LEN + 1)) {

        ov_log_error("app_name exceeds max length of %zu",
                     (size_t)APP_NAME_MAX_LEN);
        goto error;
    }

    /* The name of a file within the config directory: "../x" was a file
     * outside of it. */
    if ((0 == app_name[0]) || (0 != strchr(app_name, '/')) ||
        (0 == strcmp(app_name, ".")) || (0 == strcmp(app_name, ".."))) {

        ov_log_error("app_name is no name of a file");
        goto error;
    }

    int num_printed =
        snprintf(config_file, CONFIG_FILE_MAXLEN, "%s/%s%s",
                 OV_DEFAULT_CONFIG_DIRECTORY, app_name, CONFIG_FILE_POSTFIX);

    if ((num_printed < 1) || ((size_t)num_printed >= CONFIG_FILE_MAXLEN))
        goto error;

    return config_file;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

typedef struct {

    const char *ending;
    const char *name;
    ov_value *(*parse)(const char *buffer, size_t size,
                       ov_value_config config, ov_value_error *err);

} config_format;

/*---------------------------------------------------------------------------*/

/* The format is told by the ending of the file name: YAML without any, or with
 * some other one */
static const config_format *format_of(const char *path) {

    static const config_format yaml = {"", "YAML", ov_value_yaml_parse};

    static const config_format others[] = {
        {".json", "JSON", ov_value_json_parse},
        {".toml", "TOML", ov_value_toml_parse}};

    const char *name = strrchr(path, '/');
    const char *ending = strrchr(name ? name : path, '.');

    for (size_t i = 0; ending && (i < sizeof(others) / sizeof(others[0])); i++) {
        if (0 == strcasecmp(ending, others[i].ending)) return &others[i];
    }

    return &yaml;
}

/*---------------------------------------------------------------------------*/

/* Read all of fd, which is the file checked before: reading by path again
 * would read whatever is there by then */
static char *read_fd(const char *path, int fd, size_t max, size_t *size) {

    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);

    while (buf) {

        if (len > max) {
            ov_log_error("config %s exceeds %zu bytes", path, max);
            break;
        }

        if (len == cap) {

            char *bigger = realloc(buf, 2 * cap);
            if (!bigger)
                break;

            buf = bigger;
            cap *= 2;
        }

        ssize_t got = read(fd, buf + len, cap - len);

        if (0 == got) {
            *size = len;
            return buf;
        }

        if (0 > got) {

            if (EINTR == errno)
                continue;

            char errbuf[128] = {0};
            ov_log_error("READ, file (%s) %s.", path,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            break;
        }

        len += (size_t)got;
    }

    free(buf);
    return NULL;
}

/*---------------------------------------------------------------------------*/

static ov_value *load_file(const char *path, int fd) {

    const config_format *format = format_of(path);
    ov_value_config config = ov_value_config_default();

    size_t size = 0;
    char *content = read_fd(path, fd, config.limits.max_input_size, &size);
    if (!content)
        return NULL;

    ov_value_error err = {0};
    ov_value *value = format->parse(content, size, config, &err);
    free(content);

    if (!value) {
        ov_log_error("config %s is no valid %s: %s (line %zu, column %zu)",
                     path, format->name, err.message, err.line, err.column);
        return NULL;
    }

    /* Almost any text is valid YAML (some string), an empty file is null:
     * neither is a config */
    if (!ov_value_is_object(value)) {
        ov_log_error("config %s has no keys and values (read as %s)", path,
                     format->name);
        return ov_value_free(value);
    }

    return value;
}

/*---------------------------------------------------------------------------*/

ov_value *ov_config_load(const char *path) {

    if (!path || (0 == path[0]) || (OV_CONFIG_ARGS_INVALID == path) ||
        (VERSION_REQUEST_ONLY == path))
        goto error;

    /* The config holds secrets (e.g. the bind password of LDAP) and says
     * what the service trusts: anybody who may change it controls the
     * service */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("READ, file (%s) %s.", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    struct stat st = {0};
    if (0 != fstat(fd, &st)) {
        char errbuf[128] = {0};
        ov_log_error("READ, file (%s) %s.", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        close(fd);
        goto error;
    }

    if (!S_ISREG(st.st_mode)) {
        ov_log_error("config %s is not a regular file", path);
        close(fd);
        goto error;
    }

    if (st.st_mode & S_IWOTH) {
        ov_log_error("config %s is writable by anybody - not used", path);
        close(fd);
        goto error;
    }

    if ((0 != st.st_uid) && (geteuid() != st.st_uid))
        ov_log_warning("config %s is owned by another user (%u), who may "
                       "change it",
                       path, (unsigned)st.st_uid);

    if (st.st_mode & S_IWGRP)
        ov_log_warning("config %s is writable by its group", path);

    if (st.st_mode & S_IROTH)
        ov_log_warning("config %s is readable by anybody, secrets in it "
                       "are not (chmod o-r)",
                       path);

    /* The file checked is the one read: no window to swap it by path */
    ov_value *value = load_file(path, fd);
    close(fd);
    return value;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_config_path_from_command_line(size_t argc, char **argv) {

    /* getopt is not 0-pointer safe */
    if (0 == argv)
        return 0;

    char *optstring = "c:v";

    /* getopt keeps its position in globals: without a reset a second call
     * (or one after main parsed its own options) saw nothing */
    ov_reset_getopt();

    const char *path = NULL;
    bool invalid = false;

    int c = 0;

    /* All of the command line is looked at: an unknown option (e.g. -C
     * for -c), or -c without a path, was skipped, and the program ran with
     * its default config instead of the one meant. */

    while (-1 != (c = getopt((int)argc, argv, optstring))) {

        switch (c) {

        case 'c':
            path = optarg;
            break;

        case 'v':
            OV_VERSION_PRINT(stderr);
            return VERSION_REQUEST_ONLY;
            break;

        default:
            // getopt said what it did not understand
            invalid = true;
            break;
        };
    };

    // arguments which are no options, e.g. the path without -c
    if (optind < (int)argc) {
        fprintf(stderr, "%s: unexpected argument -- '%s'\n", argv[0],
                argv[optind]);
        invalid = true;
    }

    if (invalid) {
        fprintf(stderr, "usage: %s [-c <config file>] [-v]\n", argv[0]);
        return OV_CONFIG_ARGS_INVALID;
    }

    return path;
}

/*---------------------------------------------------------------------------*/

ov_value *ov_config_from_command_line(size_t argc, char *argv[]) {

    const char *path = ov_config_path_from_command_line(argc, argv);

    if ((VERSION_REQUEST_ONLY == path) || (OV_CONFIG_ARGS_INVALID == path))
        return 0;

    return ov_config_load(path);
}

/*----------------------------------------------------------------------------*/

double ov_config_double_or_default(ov_value const *jval, char const *key,
                                   double default_val) {

    ov_value *ival = ov_value_object_get(jval, key);

    if (!ov_value_is_number(ival)) {
        return default_val;
    } else {
        return ov_value_get_number(ival);
    }
}

/*----------------------------------------------------------------------------*/

uint32_t ov_config_u32_or_default(ov_value const *jval, char const *key,
                                  uint32_t default_val) {

    ov_value *ival = ov_value_object_get(jval, key);

    if (!ov_value_is_number(ival))
        return default_val;

    double dval = ov_value_get_number(ival);
    double uint32max = (double)UINT32_MAX;

    if (!(dval >= 0) || (uint32max < dval)) {
        ov_log_error("%s out of range (expect value in [0;%" PRIu32 "]",
                     ov_string_sanitize(key), UINT32_MAX);
        return default_val;
    } else if (floor(dval) != dval) {
        ov_log_error("%f should be an integer", dval);
        return default_val;
    } else {
        return (uint32_t)dval;
    }
}

/*----------------------------------------------------------------------------*/

uint64_t ov_config_u64_or_default(ov_value const *jval, char const *key,
                                  uint64_t default_val) {

    ov_value *ival = ov_value_object_get(jval, key);

    if (!ov_value_is_number(ival))
        return default_val;

    double dval = ov_value_get_number(ival);

    /* 2^64, the first value which is no uint64_t. UINT64_MAX as double IS
     * 2^64, which passed the check "not above" and was converted (which
     * is undefined, the result was 0 or UINT64_MAX). NaN is no value. */
    const double uint64_end = 18446744073709551616.0;

    if (!(dval >= 0) || !(dval < uint64_end)) {
        ov_log_error("%s out of range (expect value in [0;%" PRIu64 "]",
                     ov_string_sanitize(key), UINT64_MAX);
        return default_val;
    } else if (floor(dval) != dval) {
        ov_log_error("%f should be an integer", dval);
        return default_val;
    } else if (!ov_value_is_number(ival)) {
        return default_val;
    } else {
        return (uint64_t)dval;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_config_bool_or_default(ov_value const *jval, char const *key,
                               bool default_val) {

    ov_value *boolval = ov_value_object_get(jval, key);

    if (ov_value_is_true(boolval)) {
        return true;
    } else if (ov_value_is_false(boolval)) {
        return false;
    } else {
        return default_val;
    }
}

/*----------------------------------------------------------------------------*/

ov_socket_configuration ov_config_socket_configuration_or_default(
    ov_value const *jcfg, char const *key,
    ov_socket_configuration default_socket) {

    ov_value const *socket_json = ov_value_pointer_get(jcfg, key);

    ov_socket_configuration scfg =
        ov_socket_configuration_from_value(socket_json, default_socket);

    return scfg;
}

/*----------------------------------------------------------------------------*/
