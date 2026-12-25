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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include <math.h>
#include "../include/ov_config_log.h"

#include <errno.h>
#include <fcntl.h>
#include <ov_log/ov_log.h>
#include <ov_log/ov_log_forward.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <ov_arch/ov_arch.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_utils.h>
#include <string.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static ov_log_level ov_log_level_from_value(ov_value const *jval) {

    if (0 == jval)
        goto error;

    char const *level =
        ov_value_get_string(ov_value_pointer_get(jval, "/" OV_KEY_LEVEL));

    return ov_log_level_from_string(level);

error:

    return OV_LOG_INVALID;
}

/*----------------------------------------------------------------------------*/

static int create_log_file(char const *path) {

    if (0 == path)
        return -1;

    /* A log file is no program: not executable, to be read by the group.
     * O_NONBLOCK prevents blocking if path is a FIFO; fstat verifies S_ISREG. */
    int fh = open(path,
                  O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW |
                      O_NONBLOCK,
                  S_IRUSR | S_IWUSR | S_IRGRP);

    if (0 <= fh) {
        struct stat st = {0};
        int rc = fstat(fh, &st);
        if ((0 != rc) || !S_ISREG(st.st_mode)) {
            int err = (0 != rc) ? errno : EINVAL;
            close(fh);
            errno = err;
            fh = -1;
        } else {
            int fl = fcntl(fh, F_GETFL, 0);
            if ((0 <= fl) && (0 != (fl & O_NONBLOCK))) {
                (void)fcntl(fh, F_SETFL, fl & ~O_NONBLOCK);
            }

            /* The mode of open() is for new files only: an existing one
             * is narrowed to rw-r----- as well, nothing is added. Only the
             * owner may change it: else it is written as it is. */
            mode_t const allowed = S_IRUSR | S_IWUSR | S_IRGRP;
            mode_t const current = st.st_mode & 07777;

            if ((0 != (current & ~allowed)) &&
                (0 != fchmod(fh, current & allowed))) {
                char errbuf[128] = {0};
                ov_log_warning("Could not restrict the mode of log file %s "
                               "to 0640: %s",
                               path,
                               ov_arch_strerror(errno, errbuf,
                                                sizeof(errbuf)));
            }
        }
    }

    /* With a standard stream closed the file got its number, and 0 is no
     * output for the log */
    if ((0 <= fh) && (3 > fh)) {
        int low = fh;
        fh = fcntl(low, F_DUPFD_CLOEXEC, 3);
        int error = errno;
        close(low);
        errno = error;
    }

    if (0 > fh) {
        char errbuf[128] = {0};
        ov_log_error("Could not open log file %s: %s - logging to stderr", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
    }

    return fh;
}

/*----------------------------------------------------------------------------*/

/* @param fmt   the one without "format" in jval, or if it is not valid: the one
 *              around, OV_LOG_TEXT if there is none */
static ov_log_format format_from_value(ov_value const *jval,
                                       ov_log_format fmt) {

    jval = ov_value_pointer_get(jval, "/" OV_KEY_FORMAT);

    if (0 == jval) {
        return fmt;
    }

    char const *fmt_str = ov_value_get_string(jval);

    if (0 == fmt_str) {
        ov_log_error("Invalid config: " OV_KEY_FORMAT " is not a string - "
                     "falling back to the format around it, or the default");
        return fmt;
    }

    // the keyword, not something which starts with it ("jsonx")
    if (0 == strcmp(fmt_str, OV_KEY_JSON)) {
        return OV_LOG_JSON;
    }

    if (0 == strcmp(fmt_str, OV_KEY_PLAIN_TEXT)) {
        return OV_LOG_TEXT;
    }

    ov_log_error("Invalid config: Unknown format '%s' - falling back to the "
                 "format around it, or the default",
                 fmt_str);

    return fmt;
}

/*----------------------------------------------------------------------------*/

/* A number of messages or files: an integer of 0 (use the default) up to
 * UINT32_MAX. A value which is not set is 0. */
static bool rotation_count(ov_value const *jval, size_t *count) {

    *count = 0;

    if (0 == jval)
        return true;

    double number = ov_value_get_number(jval);

    if (!(number >= 0) || (number > (double)UINT32_MAX) ||
        (floor(number) != number))
        return false;

    *count = (size_t)number;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool configure_log_rotation(ov_log_output *out, ov_value const *jval) {

    ov_value const *max_num_messages_jval =
        ov_value_pointer_get(jval, "/" OV_KEY_ROTATE_AFTER_MESSAGES);

    ov_value const *max_num_files_jval =
        ov_value_pointer_get(jval, "/" OV_KEY_KEEP_FILES);

    if ((0 == max_num_messages_jval) && (0 == max_num_files_jval)) {
        goto finish;
    }

    if ((0 != max_num_messages_jval) &&
        (!ov_value_is_number(max_num_messages_jval))) {

        ov_log_error("Log config invalid: %s is not a number",
                     OV_KEY_ROTATE_AFTER_MESSAGES);
        goto error;
    }

    if ((0 != max_num_files_jval) && (!ov_value_is_number(max_num_files_jval))) {

        ov_log_error("Log config invalid: %s is not a number",
                     OV_KEY_KEEP_FILES);
        goto error;
    }

    /* Counts: the numbers were converted to size_t as they were, -5 was
     * 18446744073709551611 files to keep (and the conversion of a
     * negative or too large double is undefined). */

    size_t messages_per_file = 0;
    size_t max_num_files = 0;

    if (!rotation_count(max_num_messages_jval, &messages_per_file)) {

        ov_log_error("Log config invalid: %s is not a count",
                     OV_KEY_ROTATE_AFTER_MESSAGES);
        goto error;
    }

    if (!rotation_count(max_num_files_jval, &max_num_files)) {

        ov_log_error("Log config invalid: %s is not a count",
                     OV_KEY_KEEP_FILES);
        goto error;
    }

    if (0 == messages_per_file) {
        messages_per_file = OV_DEFAULT_LOG_MESSAGES_PER_FILE;
    }

    if (0 == max_num_files) {
        max_num_files = OV_DEFAULT_LOG_MAX_NUM_FILES;
    }

    out->log_rotation.use = true;
    out->log_rotation.max_num_files = max_num_files;
    out->log_rotation.messages_per_file = messages_per_file;

finish:

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

ov_log_output ov_log_output_from_value(ov_value const *jval) {

    ov_log_output out = {0};

    if (0 == jval) {
        ov_log_error("No JSON - 0 pointer");
        goto error;
    }

    ov_value const *sjval = ov_value_pointer_get(jval, "/" OV_KEY_SYSTEMD);

    /* A wrong type would switch the log off without a word: stdout instead.
     * In YAML 1.2 yes and no are strings. */
    if ((0 != sjval) && !ov_value_is_bool(sjval)) {
        ov_log_error("Log config invalid: %s is no boolean (true or false) - "
                     "logging to stdout",
                     OV_KEY_SYSTEMD);
        out.filehandle = STDOUT_FILENO;
        goto finish;
    }

    if (ov_value_is_true(sjval)) {
        out.use.systemd = true;
    }

    ov_value const *fjval = ov_value_pointer_get(jval, "/" OV_KEY_FILE);

    if (0 == fjval) {
        goto finish;
    }

    ov_log_format format = format_from_value(jval, OV_LOG_TEXT);

    if (ov_value_is_object(fjval)) {
        // (its "text" replaces a "json" around it as well)
        format = format_from_value(fjval, format);
        jval = fjval;
    }

    char const *path =
        ov_value_get_string(ov_value_pointer_get(jval, "/" OV_KEY_FILE));

    if (0 == path) {
        ov_log_error("Log config invalid: %s is no path - logging to stdout",
                     OV_KEY_FILE);
        out.format = format;
        out.filehandle = STDOUT_FILENO;
        goto finish;
    }

    out.format = format;

    if (0 == strcmp("stdout", path)) {
        out.filehandle = 1;
        goto finish;
    }

    if (0 == strcmp("stderr", path)) {
        out.filehandle = 2;
        goto finish;
    }

    out.filehandle = create_log_file(path);

    if (0 > out.filehandle) {

        // no scope is silent because of a file which cannot be written
        out.filehandle = STDERR_FILENO;

    } else {
        if (!configure_log_rotation(&out, jval)) {
            out.log_rotation.use = false;
        }

        if (out.log_rotation.use) {
            out.log_rotation.path = strdup(path);
            if (0 == out.log_rotation.path) {
                out.log_rotation.use = false;
            }
        }
    }

finish:
error:

    return out;
}

/*----------------------------------------------------------------------------*/

/* Whether a scope says where to log to. "systemd" : false alone does as well:
 * nowhere. */
static bool names_output(ov_value const *jval) {

    return (0 != ov_value_pointer_get(jval, "/" OV_KEY_SYSTEMD)) ||
           (0 != ov_value_pointer_get(jval, "/" OV_KEY_FILE));
}

/*----------------------------------------------------------------------------*/

/* output_jval: the scope which names the output, jval or one around it. 0 if
 * none does: stdout, the default of the log. So a module for which only the
 * level is set logs to the output around it. */
static void set_output_from_value(char const *module, char const *function,
                                  ov_value const *jval,
                                  ov_value const *output_jval) {

    ov_log_level level = ov_log_level_from_value(jval);
    const bool unknown =
        (OV_LOG_INVALID == level) &&
        (0 != ov_value_pointer_get(jval, "/" OV_KEY_LEVEL));

    if (OV_LOG_INVALID == level) {
        level = OV_LOG_INFO;
    }

    ov_log_output out = {.filehandle = STDOUT_FILENO};

    if (0 != output_jval)
        out = ov_log_output_from_value(output_jval);

    if ((jval != output_jval) &&
        (0 != ov_value_pointer_get(jval, "/" OV_KEY_FORMAT)))
        out.format = format_from_value(jval, out.format);

    /* The file opened here belongs to the log from now on. Scopes with the
     * same file share its descriptor and its rotation. */
    errno = 0;
    int old_fh = ov_log_set_output_file(module, function, level, out);
    int set_err = errno;

    if (0 != out.log_rotation.path) {
        free(out.log_rotation.path);
        out.log_rotation.path = 0;
    }

    if (0 != set_err) {
        if (2 < out.filehandle) {
            close(out.filehandle);
        }
        ov_log_error("Could not set the log output, the previous one is kept");
        return;
    }

    if (2 < old_fh) {
        ov_log_error("Overwriting open file handle ...");
        close(old_fh);
    }

    // (told once the output is set: it is the one which is read)
    if (unknown) {
        char const *name =
            ov_value_get_string(ov_value_pointer_get(jval, "/" OV_KEY_LEVEL));
        ov_log_error("Unknown log level \"%s\" - " OV_KEY_LEVEL
                     " \"%s\" is used",
                     name ? name : "(no string)",
                     ov_log_level_to_string(OV_LOG_INFO));
    }
}

/*----------------------------------------------------------------------------*/

struct scope {

    char const *module;
    ov_value const *output; // the scope around which names one, or 0
};

static bool configure_function(const char *key, ov_value *value, void *data) {

    struct scope const *around = data;
    char const *module = around->module;

    ov_log_info("Log: Configuring for module %s function %s", module, key);

    ov_value *jval = ov_value_cast(value);

    if (0 == jval) {
        ov_log_critical("Internal error: Expected value pointer, got something "
                        "else");
        return false;
    }

    set_output_from_value(module, key, jval,
                          names_output(jval) ? jval : around->output);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool configure_module(const char *key, ov_value *value, void *data) {

    struct scope const *around = data;

    ov_log_info("Log: Configuring for module %s", key);

    ov_value *jval = ov_value_cast(value);

    if (0 == jval) {
        ov_log_critical("Internal error: Expected value pointer, got something "
                        "else");
        return false;
    }

    struct scope scope = {
        .module = key,
        .output = names_output(jval) ? jval : around->output,
    };

    set_output_from_value(key, 0, jval, scope.output);

    ov_value const *functions = ov_value_pointer_get(jval, "/" OV_KEY_FUNCTIONS);
    ov_value_object_for_each(functions, &scope, configure_function);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_config_log_from_value(ov_value const *jval) {

    if (0 == jval) {
        return false;
    }

    const ov_value *conf = ov_value_pointer_get(jval, "/" OV_KEY_LOGGING);

    if (0 == conf) {
        conf = jval;
    }

    struct scope global = {.output = names_output(conf) ? conf : 0};

    set_output_from_value(0, 0, conf, global.output);

    ov_value const *forward = ov_value_pointer_get(conf, "/" OV_KEY_FORWARD);

    if ((0 != forward) &&
        !ov_log_forward_set_level(
            ov_log_level_from_string(ov_value_get_string(forward)))) {
        ov_log_error("Invalid config: " OV_KEY_FORWARD " is no log level, all "
                     "messages are forwarded");
    }

    ov_value const *modules = ov_value_pointer_get(conf, "/" OV_KEY_MODULES);

    ov_value_object_for_each(modules, &global, configure_module);

    return true;
}

/*----------------------------------------------------------------------------*/
