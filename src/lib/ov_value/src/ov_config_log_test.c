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
        @date           2021-09-14

        ------------------------------------------------------------------------
*/

#include "ov_config_log.c"

#include <ov_base/ov_dir.h>
#include <ov_base/ov_utils.h>
#include <ov_base/ov_file.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static bool output_empty(ov_log_output out) {

    if (0 != out.filehandle) {
        return false;
    }

    if (0 != out.format) {
        return false;
    }

    if (out.use.systemd) {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void lets_log_something(ov_log_level level) {

    ov_log_ng(level, __FILE__, __FUNCTION__, __LINE__, "LOGGED SOMETHIN");
}

/*----------------------------------------------------------------------------*/

#define OUR_TEMP_DIR "/tmp/ov_config_log"

/*****************************************************************************
                                     Files
 ****************************************************************************/

static bool file_object_empty(FILE *f) {

    long old_pos = ftell(f);
    OV_ASSERT(0 <= old_pos);

    int retval = fseek(f, 0, SEEK_END);
    OV_ASSERT(0 <= retval);

    bool is_empty = 0 == ftell(f);

    retval = fseek(f, old_pos, SEEK_SET);
    OV_ASSERT(0 <= retval);

    return is_empty;
}

/*----------------------------------------------------------------------------*/

static bool file_empty(char *path) {

    FILE *f = fopen(path, "r");

    if (0 == f)
        return true;

    bool empty = file_object_empty(f);

    fclose(f);

    return empty;
}

/*----------------------------------------------------------------------------*/

static bool file_object_clear(FILE *f) {
    int retval = fseek(f, 0, SEEK_SET);
    OV_ASSERT(0 <= retval);
    return 0 == ftruncate(fileno(f), 0);
}

/*----------------------------------------------------------------------------*/

static bool file_clear(char const *path) {

    FILE *f = fopen(path, "w+");
    if (0 == f)
        return false;
    bool clear = file_object_clear(f);
    fclose(f);

    return clear;
}

/*****************************************************************************
                                     STDOUT
 ****************************************************************************/

#define STDOUT_FILE OUR_TEMP_DIR "/stdout"

static bool stdout_empty(void) { return file_object_empty(stdout); }

/*----------------------------------------------------------------------------*/

static bool stdout_clear(void) { return file_object_clear(stdout); }

/*----------------------------------------------------------------------------*/

static bool stdout_redirect(void) {
    return stdout == freopen(STDOUT_FILE, "w+", stdout);
}

/*****************************************************************************
                                     STDERR
 ****************************************************************************/

#define STDERR_FILE OUR_TEMP_DIR "/stderr"

static bool stderr_empty(void) { return file_object_empty(stderr); }

/*----------------------------------------------------------------------------*/

static bool stderr_clear(void) { return file_object_clear(stderr); }

/*----------------------------------------------------------------------------*/

static bool stderr_redirect(void) {
    return stderr == freopen(STDERR_FILE, "w+", stderr);
}

/*----------------------------------------------------------------------------*/

static ov_value *json_from_string(char const *str) {
    OV_ASSERT(0 != str);
    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*****************************************************************************
                                     Tests
 ****************************************************************************/

static int init(void) {

    ov_dir_tree_remove(OUR_TEMP_DIR);
    ov_dir_tree_create(OUR_TEMP_DIR);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_log_output log_output_from_string(char const *str) {

    ov_value *log_json = json_from_string(str);

    TEST_ASSERT(0 != log_json);

    ov_log_output out = ov_log_output_from_value(log_json);

    log_json = ov_value_free(log_json);
    TEST_ASSERT(0 == log_json);

    return out;
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_output_from_value(void) {

    ov_log_output out = ov_log_output_from_value(0);
    testrun(output_empty(out));

    out = log_output_from_string("{"
                                 "\"" OV_KEY_FORMAT "\" : \"" OV_KEY_JSON "\","
                                 "\"" OV_KEY_LEVEL "\" : \"info\","
                                 "\"" OV_KEY_SYSTEMD "\" : true"
                                 "}");

    testrun(!output_empty(out));

    testrun(out.use.systemd);
    testrun(0 == out.filehandle);
    testrun(!out.log_rotation.use);
    testrun(0 == out.format);

    // Log level is not part of output def. - it is not deserialized here
    // therefore

#define LOG_FILE_NAME OUR_TEMP_DIR "/output_from_string"

    memset(&out, 0, sizeof(out));

    out = log_output_from_string("{"
                                 "\"" OV_KEY_FILE "\" : \"" LOG_FILE_NAME "\","
                                 "\"" OV_KEY_FORMAT "\" : \"" OV_KEY_JSON "\","
                                 "\"" OV_KEY_LEVEL "\" : \"info\","
                                 "\"" OV_KEY_SYSTEMD "\" : false"
                                 "}");

    testrun(!output_empty(out));

    testrun(!out.use.systemd);
    testrun(0 != out.filehandle);
    testrun(!out.log_rotation.use);
    testrun(OV_LOG_JSON == out.format);

    close(out.filehandle);

    memset(&out, 0, sizeof(out));

    remove(LOG_FILE_NAME);

    // Check extended file config format - no log rotation

    out = log_output_from_string("{"
                                 "\"" OV_KEY_FILE "\" : {"
                                 "\"" OV_KEY_FILE "\":\"" LOG_FILE_NAME ".r\""
                                 "},"
                                 "\"" OV_KEY_FORMAT "\" : \"" OV_KEY_JSON "\","
                                 "\"" OV_KEY_LEVEL "\" : \"info\","
                                 "\"" OV_KEY_SYSTEMD "\" : false"
                                 "}");

    testrun(!out.use.systemd);
    testrun(0 != out.filehandle);
    testrun(!out.log_rotation.use);
    testrun(0 == out.log_rotation.path);

    testrun(OV_LOG_JSON == out.format);

    close(out.filehandle);
    memset(&out, 0, sizeof(out));

    remove(LOG_FILE_NAME ".r");

    //
    // Check extended file config format with log rotation

    out = log_output_from_string("{"
                                 "\"" OV_KEY_FILE "\" : {"
                                 "\"" OV_KEY_FILE "\":\"" LOG_FILE_NAME ".s\","
                                 "\"" OV_KEY_ROTATE_AFTER_MESSAGES "\": 7,"
                                 "\"" OV_KEY_KEEP_FILES "\" : 3"
                                 "},"
                                 "\"" OV_KEY_FORMAT "\" : \"" OV_KEY_JSON "\","
                                 "\"" OV_KEY_LEVEL "\" : \"info\","
                                 "\"" OV_KEY_SYSTEMD "\" : false"
                                 "}");

    testrun(!out.use.systemd);
    testrun(0 != out.filehandle);
    testrun(out.log_rotation.use);
    testrun(7 == out.log_rotation.messages_per_file);
    testrun(3 == out.log_rotation.max_num_files);
    testrun(0 != out.log_rotation.path);
    testrun(0 == strcmp(LOG_FILE_NAME ".s", out.log_rotation.path));
    testrun(OV_LOG_JSON == out.format);

    free(out.log_rotation.path);
    close(out.filehandle);
    memset(&out, 0, sizeof(out));

    remove(LOG_FILE_NAME ".s");

    out = log_output_from_string("{"
                                 "\"" OV_KEY_FILE "\" : {"
                                 "\"" OV_KEY_FILE "\":\"" LOG_FILE_NAME ".t\","
                                 "\"" OV_KEY_ROTATE_AFTER_MESSAGES "\": 7,"
                                 "\"" OV_KEY_KEEP_FILES "\" : 3"
                                 "},"
                                 "\"" OV_KEY_FORMAT "\" : \"" OV_KEY_JSON "\","
                                 "\"" OV_KEY_LEVEL "\" : \"info\","
                                 "\"" OV_KEY_SYSTEMD "\" : false"
                                 "}");

    testrun(!out.use.systemd);
    testrun(0 != out.filehandle);
    testrun(out.log_rotation.use);
    testrun(7 == out.log_rotation.messages_per_file);
    testrun(3 == out.log_rotation.max_num_files);
    testrun(0 != out.log_rotation.path);
    testrun(OV_LOG_JSON == out.format);
    testrun(0 == strcmp(LOG_FILE_NAME ".t", out.log_rotation.path));

    free(out.log_rotation.path);
    close(out.filehandle);
    memset(&out, 0, sizeof(out));

    remove(LOG_FILE_NAME ".t");

    /* A wrong type logs to stdout, not nowhere ("yes" is a string) */
    out = log_output_from_string("{\"" OV_KEY_SYSTEMD "\" : \"yes\"}");
    testrun(!out.use.systemd);
    testrun(STDOUT_FILENO == out.filehandle);
    testrun(!out.log_rotation.use);

    out = log_output_from_string("{\"" OV_KEY_FILE "\" : 42}");
    testrun(!out.use.systemd);
    testrun(STDOUT_FILENO == out.filehandle);

    out = log_output_from_string("{\"" OV_KEY_FILE "\" : {\"" OV_KEY_FILE
                                 "\" : true}}");
    testrun(STDOUT_FILENO == out.filehandle);
    testrun(!out.log_rotation.use);

    /* false alone still means nowhere */
    out = log_output_from_string("{\"" OV_KEY_SYSTEMD "\" : false}");
    testrun(output_empty(out));

#undef LOG_FILE_NAME

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int config_log_from_value_redirected(void) {

    testrun(stderr_redirect());
    testrun(stdout_redirect());
    testrun(stderr_empty());
    testrun(stdout_empty());

    // Should log stdout, up to level info
    ov_log_error("ERROR");
    ov_log_warning("WARNING");
    ov_log_info("INFO");
    ov_log_debug("DEBUG");

    testrun(!stdout_empty());
    testrun(stderr_empty());
    testrun(stdout_clear());
    testrun(stderr_clear());

    ov_log_init();

    // Should log to stdout up to level info - JSON format
    ov_log_error("ERROR");
    ov_log_warning("WARNING");
    ov_log_info("INFO");
    ov_log_debug("DEBUG");

    testrun(!stdout_empty());
    testrun(stderr_empty());
    testrun(stdout_clear());
    testrun(stderr_clear());

    ov_value *log_cfg =
        json_from_string("{"
                         "\"" OV_KEY_FORMAT "\" : \"" OV_KEY_JSON "\","
                         "\"" OV_KEY_LEVEL "\" : \"info\","
                         "\"" OV_KEY_SYSTEMD "\" : false"
                         "}");

    testrun(0 != log_cfg);

    testrun(ov_config_log_from_value(log_cfg));
    log_cfg = ov_value_free(log_cfg);

    testrun(0 == log_cfg);

    // Nowhere
    ov_log_error("ERROR");
    ov_log_warning("WARNING");
    ov_log_info("INFO");
    ov_log_debug("DEBUG");

    testrun(stdout_empty());
    testrun(stderr_empty());

    // Install log handler for another module -
    // Since we are in module 'ov_log_test.c', we should still log nowhere

#define AAA_FILE_NAME OUR_TEMP_DIR "/aaa"

    log_cfg = json_from_string("{"
                               "\"" OV_KEY_LEVEL "\" : \"info\","
                               "\"" OV_KEY_SYSTEMD "\" : false,"
                               "\"" OV_KEY_MODULES "\" : {"
                               "\"aaa\" : {"
                               "\"" OV_KEY_FILE "\" : \"" AAA_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"info\""
                               "}"
                               "}"
                               "}");

    testrun(0 != log_cfg);

    testrun(ov_config_log_from_value(log_cfg));
    log_cfg = ov_value_free(log_cfg);

    testrun(0 == log_cfg);

    ov_log_error("ERROR");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));

    // Install log file for another module and
    // another log file for our own module
    // SHould log to 'our' file but not the other one

#define OV_LOG_CONFIGURE_TEST_FILE_NAME OUR_TEMP_DIR "/ov_config_log_test_c"

    log_cfg = json_from_string("{"
                               "\"" OV_KEY_LEVEL "\" : \"info\","
                               "\"" OV_KEY_SYSTEMD "\" : false,"
                               "\"" OV_KEY_MODULES "\" : {"
                               "\"aaa\" : {"
                               "\"" OV_KEY_FILE "\" : \"" AAA_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"info\""
                               "},"
                               "\"ov_config_log_test.c\" : {"
                               "\"" OV_KEY_FILE
                               "\" : \"" OV_LOG_CONFIGURE_TEST_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"info\""
                               "}"
                               "}"
                               "}");

    testrun(0 != log_cfg);

    testrun(ov_config_log_from_value(log_cfg));
    log_cfg = ov_value_free(log_cfg);

    testrun(0 == log_cfg);

    ov_log_error("ERROR");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(!file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    testrun(file_clear(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    //
    // Install log file for another module and
    // another log file for our own module
    // Install handler for another function
    // SHould log to 'our' file but not the other one

#define LETS_LOG_SOMETHING_FILE_NAME OUR_TEMP_DIR "/lets_log_something"

    log_cfg = json_from_string("{"
                               "\"" OV_KEY_LEVEL "\" : \"info\","
                               "\"" OV_KEY_SYSTEMD "\" : false,"
                               "\"" OV_KEY_MODULES "\" : {"
                               "\"aaa\" : {"
                               "\"" OV_KEY_FILE "\" : \"" AAA_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"info\""
                               "},"
                               "\"ov_config_log_test.c\" : {"
                               "\"" OV_KEY_FILE
                               "\" : \"" OV_LOG_CONFIGURE_TEST_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"warning\","
                               "\"" OV_KEY_SYSTEMD "\" : true,"
                               "\"" OV_KEY_FUNCTIONS "\" : {"
                               "\"lets_log_something\" : {"
                               "\"" OV_KEY_FILE "\" : "
                               "\"" LETS_LOG_SOMETHING_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"warning\","
                               "\"" OV_KEY_SYSTEMD "\" : true"
                               "}"
                               "}"
                               "}"
                               "}"
                               "}");

    testrun(0 != log_cfg);

    testrun(ov_config_log_from_value(log_cfg));
    log_cfg = ov_value_free(log_cfg);

    testrun(0 == log_cfg);

    ov_log_error("ERROR");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(!file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    testrun(file_clear(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    // Now log from out of 'lets_log_something' -> Should be logged into
    // its own log file

    lets_log_something(OV_LOG_ERR);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    testrun(file_clear(LETS_LOG_SOMETHING_FILE_NAME));

    // Since we set the logging level to `warning` for lets_log_something,
    // there should nothing be logged for lets_log_something

    lets_log_something(OV_LOG_INFO);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    /*************************************************************************
                                  Log rotation
     ************************************************************************/

#define LETS_LOG_SOMETHING_FILE_NAME OUR_TEMP_DIR "/lets_log_something"

    log_cfg = json_from_string("{"
                               "\"" OV_KEY_LEVEL "\" : \"info\","
                               "\"" OV_KEY_SYSTEMD "\" : false,"
                               "\"" OV_KEY_MODULES "\" : {"
                               "\"aaa\" : {"
                               "\"" OV_KEY_FILE "\" : \"" AAA_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"info\""
                               "},"
                               "\"ov_config_log_test.c\" : {"
                               "\"" OV_KEY_FILE
                               "\" : \"" OV_LOG_CONFIGURE_TEST_FILE_NAME "\","
                               "\"" OV_KEY_LEVEL "\" : \"warning\","
                               "\"" OV_KEY_SYSTEMD "\" : true,"
                               "\"" OV_KEY_FUNCTIONS "\" : {"
                               "\"lets_log_something\" : {"
                               "\"" OV_KEY_FILE "\" : "
                               "\"" LETS_LOG_SOMETHING_FILE_NAME "\","
                               "\"" OV_KEY_ROTATE_AFTER_MESSAGES "\": 3,"
                               "\"" OV_KEY_KEEP_FILES "\" : 3,"
                               "\"" OV_KEY_LEVEL "\" : \"warning\","
                               "\"" OV_KEY_SYSTEMD "\" : true"
                               "}"
                               "}"
                               "}"
                               "}"
                               "}");

    testrun(0 != log_cfg);

    testrun(ov_config_log_from_value(log_cfg));
    log_cfg = ov_value_free(log_cfg);

    testrun(0 == log_cfg);

    ov_log_error("ERROR");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(!file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    testrun(file_clear(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    // Now log from out of 'lets_log_something' -> Should be logged into
    // its own log file

    lets_log_something(OV_LOG_ERR);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    testrun(file_clear(LETS_LOG_SOMETHING_FILE_NAME));

    // Since we set the logging level to `warning` for lets_log_something,
    // there should nothing be logged for lets_log_something

    lets_log_something(OV_LOG_INFO);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(AAA_FILE_NAME));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME ".001"));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME ".002"));

    testrun(file_empty(OV_LOG_CONFIGURE_TEST_FILE_NAME));

    // Check log rotates, we set max messages to 3
    lets_log_something(OV_LOG_ERR);

    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME ".001"));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME ".002"));

    lets_log_something(OV_LOG_ERR);
    lets_log_something(OV_LOG_ERR);
    lets_log_something(OV_LOG_ERR);

    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME ".001"));
    testrun(file_empty(LETS_LOG_SOMETHING_FILE_NAME ".002"));

    lets_log_something(OV_LOG_ERR);
    lets_log_something(OV_LOG_ERR);
    lets_log_something(OV_LOG_ERR);

    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME));
    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME ".001"));
    testrun(!file_empty(LETS_LOG_SOMETHING_FILE_NAME ".002"));

    /*************************************************************************
                              Log to existing file
     ************************************************************************/

    ov_log_close();

#define EXISTING_LOG_FILE OUR_TEMP_DIR "/we_exist"

    char const test_content[] = "denn weit und breit sieht sie ueber die "
                                "welten all\n";

    log_cfg = json_from_string("{"
                               "\"" OV_KEY_LEVEL "\" : \"info\","
                               "\"" OV_KEY_SYSTEMD "\" : false,"
                               "\"" OV_KEY_FILE "\" : \"" EXISTING_LOG_FILE "\""
                               "}");

    testrun(0 != log_cfg);
    testrun(ov_config_log_from_value(log_cfg));

    ov_log_error(test_content);

    ov_log_close();

    // Ensure we actually created the file
    ssize_t file_size = ov_file_read_check_get_bytes(EXISTING_LOG_FILE);

    testrun(0 < file_size);

    // Now reconfigure with same file again...

    testrun(ov_config_log_from_value(log_cfg));
    log_cfg = ov_value_free(log_cfg);

    testrun(0 == log_cfg);

    ov_log_error(test_content);
    ov_log_warning(test_content);

    testrun(stdout_empty());
    testrun(stderr_empty());

    // Ensure our log file grew

    ssize_t new_file_size = ov_file_read_check_get_bytes(EXISTING_LOG_FILE);

    testrun(0 < new_file_size);
    testrun((size_t)file_size < (size_t)new_file_size);

    /*************************************************************************
                                   Tear down
     ************************************************************************/

    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* stdout and stderr are redirected to files by the test above, to check
 * what is logged to them. They were never set back: the result of this
 * test, a failure of it included, and the summary of all tests were
 * written to files which tear_down removes. */

static int test_ov_config_log_from_value(void) {

    fflush(stdout);
    fflush(stderr);

    int saved_out = dup(STDOUT_FILENO);
    int saved_err = dup(STDERR_FILENO);

    testrun(-1 < saved_out);
    testrun(-1 < saved_err);

    int result = config_log_from_value_redirected();

    // the output of a failure, to be shown at the original stderr
    char captured[2048] = {0};

    fflush(stderr);
    FILE *f = fopen(STDERR_FILE, "r");
    if (0 != f) {
        size_t bytes = fread(captured, 1, sizeof(captured) - 1, f);
        captured[bytes] = 0;
        fclose(f);
    }

    ov_log_close();

    fflush(stdout);
    fflush(stderr);

    bool restored = (STDOUT_FILENO == dup2(saved_out, STDOUT_FILENO)) &&
                    (STDERR_FILENO == dup2(saved_err, STDERR_FILENO));

    close(saved_out);
    close(saved_err);

    clearerr(stdout);
    clearerr(stderr);

    testrun(restored);

    if (0 > result) {
        fprintf(stderr, "%s", captured);
        return result;
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_log_output_limits(void) {

#define LIMITS_LOG_FILE OUR_TEMP_DIR "/limits"

#define OUTPUT_WITH(fmt, rotation)                                             \
    log_output_from_string("{"                                                 \
                           "\"" OV_KEY_FILE "\" : {"                           \
                           "\"" OV_KEY_FILE "\":\"" LIMITS_LOG_FILE "\""       \
                           rotation "},"                                       \
                           "\"" OV_KEY_FORMAT "\" : \"" fmt "\""               \
                           "}")

#define OUTPUT_DONE(out)                                                       \
    do {                                                                       \
        if (2 < out.filehandle)                                                \
            close(out.filehandle);                                             \
        if (0 != out.log_rotation.path)                                        \
            free(out.log_rotation.path);                                       \
        memset(&out, 0, sizeof(out));                                          \
    } while (0)

    remove(LIMITS_LOG_FILE);

    ov_log_output out = OUTPUT_WITH(
        "json", ",\"" OV_KEY_ROTATE_AFTER_MESSAGES "\":10,"
                "\"" OV_KEY_KEEP_FILES "\":3");

    testrun(2 < out.filehandle);
    testrun(OV_LOG_JSON == out.format);
    testrun(out.log_rotation.use);
    testrun(10 == out.log_rotation.messages_per_file);
    testrun(3 == out.log_rotation.max_num_files);

    /* A log file is to be read and written, not executed: it was created
     * with mode 0700. */

    struct stat statbuf = {0};
    testrun(0 == fstat(out.filehandle, &statbuf));
    testrun(0 == (statbuf.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)));
    testrun(0 == (statbuf.st_mode & (S_IWGRP | S_IWOTH | S_IROTH)));
    testrun(S_IRUSR == (statbuf.st_mode & S_IRUSR));
    testrun(S_IWUSR == (statbuf.st_mode & S_IWUSR));

    OUTPUT_DONE(out);

    /* An existing file is narrowed to 0640 as well, nothing is added */

    testrun(0 == chmod(LIMITS_LOG_FILE, 0666));
    out = OUTPUT_WITH("json", "");
    testrun(2 < out.filehandle);
    testrun(0 == fstat(out.filehandle, &statbuf));
    testrun(0640 == (statbuf.st_mode & 07777));
    OUTPUT_DONE(out);

    testrun(0 == chmod(LIMITS_LOG_FILE, 0600));
    out = OUTPUT_WITH("json", "");
    testrun(2 < out.filehandle);
    testrun(0 == fstat(out.filehandle, &statbuf));
    testrun(0600 == (statbuf.st_mode & 07777));
    OUTPUT_DONE(out);

    /* Counts which are none: -5 files to keep were
     * 18446744073709551611 files. Rotation is not used then. */

    out = OUTPUT_WITH("json", ",\"" OV_KEY_KEEP_FILES "\":-5");
    testrun(!out.log_rotation.use);
    testrun(0 == out.log_rotation.max_num_files);
    OUTPUT_DONE(out);

    out = OUTPUT_WITH("json", ",\"" OV_KEY_ROTATE_AFTER_MESSAGES "\":-1");
    testrun(!out.log_rotation.use);
    OUTPUT_DONE(out);

    out = OUTPUT_WITH("json", ",\"" OV_KEY_ROTATE_AFTER_MESSAGES "\":1.5");
    testrun(!out.log_rotation.use);
    OUTPUT_DONE(out);

    out = OUTPUT_WITH("json", ",\"" OV_KEY_KEEP_FILES "\":1e30");
    testrun(!out.log_rotation.use);
    OUTPUT_DONE(out);

    // 0 is the default
    out = OUTPUT_WITH("json", ",\"" OV_KEY_KEEP_FILES "\":0");
    testrun(out.log_rotation.use);
    testrun(OV_DEFAULT_LOG_MAX_NUM_FILES == out.log_rotation.max_num_files);
    testrun(OV_DEFAULT_LOG_MESSAGES_PER_FILE ==
            out.log_rotation.messages_per_file);
    OUTPUT_DONE(out);

    /* The keyword of a format, not something which starts with it. */

    out = OUTPUT_WITH("jsonx", "");
    testrun(OV_LOG_JSON != out.format);
    OUTPUT_DONE(out);

    out = OUTPUT_WITH("text", "");
    testrun(OV_LOG_TEXT == out.format);
    OUTPUT_DONE(out);

    remove(LIMITS_LOG_FILE);

#undef OUTPUT_WITH
#undef OUTPUT_DONE

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t count_in_file(char const *path, char const *text) {

    size_t count = 0;
    char line[1024] = {0};

    FILE *f = fopen(path, "r");
    if (0 == f)
        return 0;

    while (0 != fgets(line, sizeof(line), f)) {
        if (0 != strstr(line, text))
            ++count;
    }

    fclose(f);
    return count;
}

/*----------------------------------------------------------------------------*/

#define SHARED_FILE OUR_TEMP_DIR "/shared"

#define SHARED_FILE_OBJECT(path, keep)                                         \
    "\"" OV_KEY_FILE "\" : {"                                                  \
    "\"" OV_KEY_FILE "\" : \"" path "\","                                      \
    "\"" OV_KEY_ROTATE_AFTER_MESSAGES "\" : 10,"                               \
    "\"" OV_KEY_KEEP_FILES "\" : " keep "}"

static size_t count_in_shared_files(char const *text) {

    return count_in_file(SHARED_FILE, text) +
           count_in_file(SHARED_FILE ".001", text) +
           count_in_file(SHARED_FILE ".002", text) +
           count_in_file(SHARED_FILE ".003", text);
}

/*----------------------------------------------------------------------------*/

static int check_scopes_share_file(void) {

    /* The global scope, a module and a function log to one file, with two
     * spellings of its path: a rotation by one of them is one for all, the
     * messages of the quiet scopes are in the file in use. */

    ov_log_close();

    ov_value *cfg = json_from_string(
        "{" SHARED_FILE_OBJECT(SHARED_FILE, "2") ","
        "\"" OV_KEY_MODULES "\" : {"
        "\"loud.c\" : {" SHARED_FILE_OBJECT(OUR_TEMP_DIR "/./shared", "4") ","
        "\"" OV_KEY_FUNCTIONS "\" : {"
        "\"quiet\" : {" SHARED_FILE_OBJECT(SHARED_FILE, "2") "}"
        "}}}}");

    testrun(0 != cfg);

    // set twice: a file in use already is not opened again
    for (size_t run = 0; run < 2; ++run) {

        testrun(ov_config_log_from_value(cfg));

        for (size_t i = 0; i < 100; ++i) {
            testrun(ov_log_ng(OV_LOG_INFO, "loud.c", "fn", 1, "loud %zu", i));
        }

        testrun(ov_log_ng(OV_LOG_INFO, "global.c", "fn", 1, "global %zu", run));
        testrun(ov_log_ng(OV_LOG_INFO, "loud.c", "quiet", 1, "quiet %zu", run));

        char text[32] = {0};
        snprintf(text, sizeof(text), "global %zu", run);
        testrun(1 == count_in_file(SHARED_FILE, text));
        snprintf(text, sizeof(text), "quiet %zu", run);
        testrun(1 == count_in_file(SHARED_FILE, text));

        // the highest number of files is kept, by whoever rotates
        testrun(1 == count_in_shared_files("loud 99"));
        testrun(1 == count_in_shared_files("loud 70"));
    }

    cfg = ov_value_free(cfg);

    // a rotation by the other scope keeps as many files
    for (size_t i = 0; i < 10; ++i) {
        testrun(ov_log_ng(OV_LOG_INFO, "global.c", "fn", 1, "last %zu", i));
    }

    testrun(1 == count_in_shared_files("loud 80"));
    testrun(10 == count_in_shared_files("last "));

    testrun(ov_log_close());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define NO_DIR OUR_TEMP_DIR "/no_dir"

static int check_file_not_opened(void) {

    /* A file which cannot be opened: the scope logs to stderr, the error is
     * logged, and the other scopes are configured. */

    ov_log_close();

    fflush(stderr);
    int saved_err = dup(STDERR_FILENO);
    testrun(-1 < saved_err);

    int fh = open(STDERR_FILE, O_RDWR | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
    testrun(-1 < fh);

    ov_value *global = json_from_string("{\"" OV_KEY_FILE "\" : \"" NO_DIR
                                        "/global\"}");
    ov_value *scopes = json_from_string(
        "{\"" OV_KEY_FILE "\" : \"" OUR_TEMP_DIR "/fine\","
        "\"" OV_KEY_MODULES "\" : {"
        "\"bad.c\" : {\"" OV_KEY_FILE "\" : \"" NO_DIR "/module\"},"
        "\"other.c\" : {\"" OV_KEY_FILE "\" : \"" OUR_TEMP_DIR "/other\","
        "\"" OV_KEY_FUNCTIONS "\" : {"
        "\"bad\" : {\"" OV_KEY_FILE "\" : \"" NO_DIR "/function\"}}}"
        "}}");

    testrun(0 != global);
    testrun(0 != scopes);

    bool redirected = (STDERR_FILENO == dup2(fh, STDERR_FILENO));
    close(fh);

    bool global_result = ov_config_log_from_value(global);
    ov_log_ng(OV_LOG_ERR, "x.c", "fn", 1, "global message");

    bool scopes_result = ov_config_log_from_value(scopes);
    ov_log_ng(OV_LOG_ERR, "x.c", "fn", 1, "fine message");
    ov_log_ng(OV_LOG_ERR, "bad.c", "fn", 1, "module message");
    ov_log_ng(OV_LOG_ERR, "other.c", "bad", 1, "function message");
    ov_log_ng(OV_LOG_ERR, "other.c", "fn", 1, "other message");

    ov_log_close();

    bool restored = (STDERR_FILENO == dup2(saved_err, STDERR_FILENO));
    close(saved_err);

    global = ov_value_free(global);
    scopes = ov_value_free(scopes);

    testrun(redirected);
    testrun(restored);

    testrun(global_result);
    testrun(1 == count_in_file(STDERR_FILE, "global message"));

    testrun(scopes_result);
    testrun(1 == count_in_file(STDERR_FILE, "module message"));
    testrun(1 == count_in_file(STDERR_FILE, "function message"));
    testrun(0 == count_in_file(STDERR_FILE, "fine message"));
    testrun(1 == count_in_file(OUR_TEMP_DIR "/fine", "fine message"));
    testrun(1 == count_in_file(OUR_TEMP_DIR "/other", "other message"));

    // the errors: to the output of the global scope at that time
    testrun(2 == count_in_file(OUR_TEMP_DIR "/fine", "Could not open log file"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_output_not_named(void) {

    testrun(ov_log_init());

    /* A module for which only the level is set logs to the global output */
    ov_value *cfg = json_from_string(
        "{\"" OV_KEY_LOGGING "\":{\"" OV_KEY_FILE "\":\"" OUR_TEMP_DIR
        "/all\",\"" OV_KEY_LEVEL "\":\"info\",\"" OV_KEY_MODULES
        "\":{\"ov_config_log_test.c\":{\"" OV_KEY_LEVEL
        "\":\"debug\",\"" OV_KEY_FUNCTIONS
        "\":{\"lets_log_something\":{\"" OV_KEY_LEVEL
        "\":\"error\"}}},"
        "\"silent\":{\"" OV_KEY_SYSTEMD "\":false}}}}");
    testrun(cfg);
    testrun(ov_config_log_from_value(cfg));
    cfg = ov_value_free(cfg);

    ov_log_debug("debug message");
    ov_log_ng(OV_LOG_INFO, "other", "f", 1, "global message");
    ov_log_ng(OV_LOG_DEBUG, "other", "f", 1, "global too fine");
    ov_log_ng(OV_LOG_ERR, "silent", "f", 1, "silent message");
    ov_log_ng(OV_LOG_ERR, "ov_config_log_test.c", "lets_log_something", 1,
              "function message");
    ov_log_ng(OV_LOG_INFO, "ov_config_log_test.c", "lets_log_something", 1,
              "function too fine");

    testrun(1 == count_in_file(OUR_TEMP_DIR "/all", "debug message"));
    testrun(1 == count_in_file(OUR_TEMP_DIR "/all", "global message"));
    testrun(1 == count_in_file(OUR_TEMP_DIR "/all", "function message"));
    testrun(0 == count_in_file(OUR_TEMP_DIR "/all", "too fine"));
    testrun(0 == count_in_file(OUR_TEMP_DIR "/all", "silent message"));

    /* A level which is none: info, and told */
    cfg = json_from_string("{\"" OV_KEY_LOGGING "\":{\"" OV_KEY_FILE
                           "\":\"" OUR_TEMP_DIR "/unknown\",\"" OV_KEY_LEVEL
                           "\":\"warn\"}}");
    testrun(cfg);
    testrun(ov_config_log_from_value(cfg));
    cfg = ov_value_free(cfg);
    ov_log_ng(OV_LOG_INFO, "other", "f", 1, "info message");
    ov_log_ng(OV_LOG_DEBUG, "other", "f", 1, "too fine");
    testrun(1 == count_in_file(OUR_TEMP_DIR "/unknown", "Unknown log level"));
    testrun(1 == count_in_file(OUR_TEMP_DIR "/unknown", "info message"));
    testrun(0 == count_in_file(OUR_TEMP_DIR "/unknown", "too fine"));
    testrun(0 == count_in_file(OUR_TEMP_DIR "/all", "Unknown log level"));

    /* No configuration of the log at all: the default is kept */
    cfg = json_from_string("{\"name\":\"service\"}");
    testrun(cfg);

    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    int fd = open(OUR_TEMP_DIR "/default", O_CREAT | O_RDWR | O_TRUNC, 0600);
    testrun((0 <= saved) && (0 <= fd));
    testrun(0 <= dup2(fd, STDOUT_FILENO));

    bool ok = ov_config_log_from_value(cfg);
    ov_log_ng(OV_LOG_INFO, "other", "f", 1, "default message");

    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
    close(fd);
    cfg = ov_value_free(cfg);

    testrun(ok);
    testrun(1 == count_in_file(OUR_TEMP_DIR "/default", "default message"));
    testrun(ov_log_init());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_log_format format_of(char const *config) {

    return log_output_from_string(config).format;
}

/* The format of the object of "file" counts, not only if it is "json" */
static int check_format_scopes(void) {

    static char const *outer[] = {"", "\"format\":\"text\",",
                                  "\"format\":\"json\","};
    static char const *inner[] = {"", ",\"format\":\"text\"",
                                  ",\"format\":\"json\"",
                                  ",\"format\":\"jsonx\"",
                                  ",\"format\":5"};

    for (size_t o = 0; o < 3; o++) {
        for (size_t i = 0; i < 5; i++) {

            const ov_log_format around = (2 == o) ? OV_LOG_JSON : OV_LOG_TEXT;
            ov_log_format want = around;
            if (1 == i) want = OV_LOG_TEXT;
            if (2 == i) want = OV_LOG_JSON;

            char config[200] = {0};
            snprintf(config, sizeof(config),
                     "{%s\"file\":{\"file\":\"stdout\"%s}}", outer[o],
                     inner[i]);
            testrun(want == format_of(config), "%s", config);
        }
    }

    // next to "file"
    testrun(OV_LOG_JSON ==
            format_of("{\"format\":\"json\",\"file\":\"stdout\"}"));
    testrun(OV_LOG_TEXT == format_of("{\"file\":\"stdout\"}"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_dir_tree_remove(OUR_TEMP_DIR);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_config_log", init, test_ov_log_output_from_value,
            test_ov_config_log_from_value, check_log_output_limits,
            check_scopes_share_file, check_file_not_opened,
            check_output_not_named, check_format_scopes, tear_down);
