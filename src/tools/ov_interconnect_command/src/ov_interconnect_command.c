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
        @file           ov_interconnect_command.c
        @author         Töpfer, Markus

        @date           2026-10-23


        ------------------------------------------------------------------------
*/

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_convert.h>
#include <ov_net/ov_event_loop.h>
#include <ov_base/ov_string.h>
#include <ov_value/ov_value_api.h>
#include <ov_app/ov_app.h>
#include <ov_io/ov_io.h>
#include <ov_os/ov_os_event_loop.h>

#include <errno.h>
#include <getopt.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The password of the cc socket of the interconnect:
 * OV_INTERCONNECT_PASSWORD_MAX - 1 */
#define PASSWORD_MAX 254

/* The time to get done within: unreachable, the tool waited for ever */
#define RUNTIME_USECS (10 * 1000 * 1000)

typedef enum { RESULT_PENDING = 0, RESULT_OK, RESULT_FAILED } result;

typedef struct userdata {

    char *password;
    char *loop1;
    char *loop2;
    bool on;
    int socket;

    result result;

    ov_app *app;
    ov_event_loop *loop;
    ov_io *io;

} userdata;

/* read_user_input */
typedef enum { INPUT_OK = 0, INPUT_HELP, INPUT_INVALID } input;

/*----------------------------------------------------------------------------*/

static void print_usage(void) {

    fprintf(stdout, "\n");
    fprintf(stdout, "Command an interconnect server: bridge two loops.\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "USAGE              [OPTIONS]\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "               -i,     --ip        ip to use\n");
    fprintf(stdout, "               -p,     --port      port to use\n");
    fprintf(stdout, "               -f,     --pass-file file with the "
                    "password, - for stdin\n");
    fprintf(stdout, "                                   (the file "
                    "command/password/path of\n");
    fprintf(stdout, "                                   the interconnect "
                    "config)\n");
    fprintf(stdout, "               -x,     --pass      password to use "
                    "(visible to others\n");
    fprintf(stdout, "                                   within the process "
                    "list, use -f)\n");
    fprintf(stdout, "               -a,     --loopA     loop to bridge\n");
    fprintf(stdout, "               -b,     --loopB     loop to bridge\n");
    fprintf(stdout, "               -o,     --on        [on|off]\n");
    fprintf(stdout, "               -h,     --help      print this help\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "Exits with 0 if the interconnect accepted the command.\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "The password is the one of the cc socket, which is no\n");
    fprintf(stdout, "password of a remote instance. An interconnect without\n");
    fprintf(stdout, "command/password/path uses its (deprecated) password.\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "NOTE the connection is plain TCP, the password is sent\n");
    fprintf(stdout, "     in the clear: use the tool at the host of the\n");
    fprintf(stdout, "     interconnect server (cc socket at localhost).\n");

    return;
}

/*----------------------------------------------------------------------------*/

static char *password_free(char *password) {

    if (password) {
        ov_arch_explicit_bzero(password, strlen(password));
        free(password);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/**
 * Reads the password from the first line of a file, or of stdin for "-".
 * A trailing newline (\n or \r\n) is not part of the password.
 */
static char *read_password(const char *path) {

    char buffer[PASSWORD_MAX + 3] = {0};
    FILE *file = NULL;
    char *password = NULL;

    if (!path || !path[0])
        goto done;

    if (0 == strcmp(path, "-")) {
        file = stdin;
    } else {
        file = fopen(path, "r");
    }

    if (!file) {
        fprintf(stderr, "cannot open password file %s: %s\n", path,
                strerror(errno));
        goto done;
    }

    if (!fgets(buffer, sizeof(buffer), file)) {
        fprintf(stderr, "no password within %s\n", path);
        goto done;
    }

    size_t length = strlen(buffer);

    bool newline = (length > 0) && (buffer[length - 1] == '\n');

    if (newline)
        buffer[--length] = 0;

    if ((length > 0) && (buffer[length - 1] == '\r'))
        buffer[--length] = 0;

    // some line which did not fit in the buffer
    if ((length > PASSWORD_MAX) || (!newline && !feof(file))) {
        fprintf(stderr, "password within %s is too long (max %i)\n", path,
                PASSWORD_MAX);
        goto done;
    }

    if (0 == length) {
        fprintf(stderr, "no password within %s\n", path);
        goto done;
    }

    password = strdup(buffer);

done:
    ov_arch_explicit_bzero(buffer, sizeof(buffer));

    if (file && (file != stdin))
        fclose(file);

    return password;
}

/*----------------------------------------------------------------------------*/

static bool set_string(char **target, const char *value) {

    // given twice: the first one was leaked
    *target = ov_data_pointer_free(*target);
    // ov_string_dup: up to 254 characters
    *target = strdup(value);
    return (NULL != *target);
}

/*----------------------------------------------------------------------------*/

static input read_user_input(int argc, char *argv[], char **host,
                             uint16_t *port, char **password, char **loop1,
                             char **loop2, char **on) {

    int c = 0;
    int option_index = 0;

    const char *password_file = NULL;

    while (1) {

        static struct option long_options[] = {

            /* These options don’t set a flag.
               We distinguish them by their indices. */
            {"ip", required_argument, 0, 'i'},
            {"port", required_argument, 0, 'p'},
            {"pass", required_argument, 0, 'x'},
            {"pass-file", required_argument, 0, 'f'},
            {"loopA", required_argument, 0, 'a'},
            {"loopB", required_argument, 0, 'b'},
            {"on", required_argument, 0, 'o'},
            {"help", no_argument, 0, 'h'},
            {0, 0, 0, 0}};

        /* getopt_long stores the option index here. */

        c = getopt_long(argc, argv, "i:p:x:f:a:b:o:h", long_options,
                        &option_index);

        /* Detect the end of the options. */
        if (c == -1)
            break;

        switch (c) {

        case 'h':
            print_usage();
            return INPUT_HELP;

        case 'p':

            /* Some port which was no number, or out of range, was
             * ignored: the tool connected to port 0. */
            if (!ov_convert_string_to_uint16(optarg, strlen(optarg), port) ||
                (0 == *port)) {

                fprintf(stderr, "invalid port %s\n", optarg);
                goto error;
            }
            break;

        case 'i':
            if (!set_string(host, optarg))
                goto error;
            break;

        case 'a':
            if (!set_string(loop1, optarg))
                goto error;
            break;

        case 'b':
            if (!set_string(loop2, optarg))
                goto error;
            break;

        case 'x':

            if (0 == optarg[0]) {
                fprintf(stderr, "empty password refused\n");
                goto error;
            }

            *password = password_free(*password);
            *password = strdup(optarg);

            /* The password stayed within the arguments of the process,
             * for whoever lists the processes of the host. */
            ov_arch_explicit_bzero(optarg, strlen(optarg));

            if (!*password)
                goto error;
            break;

        case 'f':
            password_file = optarg;
            break;

        case 'o':

            /* Anything but "on" was off, e.g. a typo of "on". */
            if ((0 != strcmp(optarg, "on")) && (0 != strcmp(optarg, "off"))) {
                fprintf(stderr, "invalid value of -o %s: on or off\n", optarg);
                goto error;
            }

            if (!set_string(on, optarg))
                goto error;
            break;

        default:
            goto error;
        }
    }

    if (optind < argc) {
        fprintf(stderr, "unexpected argument %s\n", argv[optind]);
        goto error;
    }

    if (password_file) {

        if (*password) {
            fprintf(stderr, "use either -x or -f\n");
            goto error;
        }

        *password = read_password(password_file);
        if (!*password)
            goto error;
    }

    return INPUT_OK;
error:
    print_usage();
    return INPUT_INVALID;
}

/*----------------------------------------------------------------------------*/

static void done(struct userdata *self, result result) {

    if (RESULT_PENDING == self->result)
        self->result = result;

    ov_event_loop_stop(self->loop);
}

/*----------------------------------------------------------------------------*/

static bool is_error(const char *event, const ov_value *input) {

    const ov_value *error = ov_value_api_get_error(input);

    if (!error && ov_value_api_get_response(input))
        return false;

    char *str = ov_value_json_encode(error);
    fprintf(stderr, "%s failed: %s\n", event, str ? str : "no response");
    str = ov_data_pointer_free(str);

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_value *register_msg_free(ov_value *msg) {

    const char *pw =
        ov_value_get_string(ov_value_pointer_get(msg, "/parameter/password"));
    if (pw) ov_arch_explicit_bzero((void *)pw, strlen(pw));
    return ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static void cb_connected(void *userdata, int connection) {

    struct userdata *self = (struct userdata *)userdata;

    self->socket = connection;

    ov_value *msg = ov_value_api_message_create("register", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *pw = ov_value_string(self->password);

    if (!par || !pw || !ov_value_object_set(par, "password", pw)) {
        if (pw) {
            const char *s = ov_value_get_string(pw);
            if (s) ov_arch_explicit_bzero((void *)s, strlen(s));
            ov_value_free(pw);
        }
        fprintf(stderr, "failed to send register\n");
        done(self, RESULT_FAILED);
    } else if (!ov_app_send(self->app, self->socket, msg)) {
        fprintf(stderr, "failed to send register\n");
        done(self, RESULT_FAILED);
    }

    msg = register_msg_free(msg);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int connection) {

    struct userdata *self = (struct userdata *)userdata;

    if (connection != self->socket)
        return;

    /* Closed by the interconnect: the tool waited for ever. */

    if (RESULT_PENDING == self->result)
        fprintf(stderr, "connection closed by the interconnect\n");

    done(self, RESULT_FAILED);
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *event_name, int socket,
                        const ov_value *input) {

    UNUSED(event_name);

    struct userdata *self = (struct userdata *)userdata;

    char *str = ov_value_json_encode(input);
    ov_log_debug("%s", str);
    str = ov_data_pointer_free(str);

    /* A refused register (e.g. a wrong password) was followed by the
     * command anyway, and the tool exited with 0. */
    if (is_error("register", input)) {
        done(self, RESULT_FAILED);
        return;
    }

    ov_value *msg = ov_value_api_message_create("loop", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, "loop1", ov_value_string(self->loop1));
    ov_value_object_set(par, "loop2", ov_value_string(self->loop2));
    if (self->on) {
        ov_value_object_set(par, "on", ov_value_true());
    } else {
        ov_value_object_set(par, "on", ov_value_false());
    }

    if (!par || !ov_app_send(self->app, socket, msg)) {
        fprintf(stderr, "failed to send loop\n");
        done(self, RESULT_FAILED);
    }

    msg = ov_value_free(msg);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_loop(void *userdata, const char *event_name, int socket,
                    const ov_value *input) {

    UNUSED(event_name);
    UNUSED(socket);

    struct userdata *self = (struct userdata *)userdata;

    char *str = ov_value_json_encode(input);
    ov_log_debug("%s", str);
    str = ov_data_pointer_free(str);

    if (is_error("loop", input)) {
        done(self, RESULT_FAILED);
        return;
    }

    fprintf(stdout, "OK bridge %s - %s %s\n", self->loop1, self->loop2,
            self->on ? "on" : "off");

    done(self, RESULT_OK);
    return;
}

/*----------------------------------------------------------------------------*/

static bool register_app_events(struct userdata *userdata) {

    if (!userdata || !userdata->app)
        goto error;

    if (!ov_app_register(userdata->app, "register", userdata,
                               cb_register))
        goto error;

    if (!ov_app_register(userdata->app, "loop", userdata, cb_loop))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char *argv[]) {

    struct userdata userdata = {.socket = -1};

    int retval = EXIT_FAILURE;

    char *on = NULL;
    char *host = NULL;
    uint16_t port = 0;

    switch (read_user_input(argc, argv, &host, &port, &userdata.password,
                            &userdata.loop1, &userdata.loop2, &on)) {

    case INPUT_OK:
        break;

    case INPUT_HELP:
        retval = EXIT_SUCCESS;
        goto error;

    default:
        goto error;
    }

    if (!on || !host || !port || !userdata.password || !userdata.loop1 ||
        !userdata.loop2) {
        fprintf(stderr, "missing option: -i, -p, -f (or -x), -a, -b and -o "
                        "are required\n");
        print_usage();
        goto error;
    }

    /* Some host which did not fit was copied without terminator */
    if (strlen(host) >= OV_HOST_NAME_MAX) {
        fprintf(stderr, "host name too long\n");
        goto error;
    }

    if (0 == ov_string_compare(on, "on"))
        userdata.on = true;

    ov_event_loop_config loop_config = (ov_event_loop_config){
        .max.sockets = ov_socket_get_max_supported_runtime_sockets(0),
        .max.timers = ov_socket_get_max_supported_runtime_sockets(0)};

    userdata.loop = ov_os_event_loop(loop_config);

    if (!userdata.loop) {
        ov_log_error("Failed to create eventloop");
        goto error;
    }

    if (!ov_event_loop_setup_signals(userdata.loop))
        goto error;

    ov_socket_configuration socket_config =
        (ov_socket_configuration){.port = port, .type = TCP, .host = {0}};

    strncpy(socket_config.host, host, OV_HOST_NAME_MAX - 1);

    userdata.io = ov_io_create((ov_io_config){.loop = userdata.loop});

    if (!userdata.io)
        goto error;

    /* Without loop the app was not created: the tool did nothing but
     * exit with 1, whatever was given. */
    userdata.app = ov_app_create(
        (ov_app_config){.loop = userdata.loop,
                        .io = userdata.io,
                        .events_in_loop = true,
                        .callbacks.userdata = &userdata,
                        .callbacks.connected = cb_connected,
                        .callbacks.close = cb_close});

    if (!userdata.app)
        goto error;

    if (!register_app_events(&userdata))
        goto error;

    /* Some interconnect which could not be reached was waited for, for
     * ever. */
    if (-1 ==
        ov_app_open_connection(
            userdata.app, (ov_io_socket_config){.socket = socket_config})) {

        fprintf(stderr, "cannot connect to %s:%" PRIu16 "\n", host, port);
        goto error;
    }

    /*  Run event loop */
    userdata.loop->run(userdata.loop, RUNTIME_USECS);

    switch (userdata.result) {

    case RESULT_OK:
        retval = EXIT_SUCCESS;
        break;

    case RESULT_PENDING:
        fprintf(stderr, "no answer of the interconnect\n");
        break;

    default:
        break;
    }

error:
    host = ov_data_pointer_free(host);
    on = ov_data_pointer_free(on);
    userdata.loop1 = ov_data_pointer_free(userdata.loop1);
    userdata.loop2 = ov_data_pointer_free(userdata.loop2);
    userdata.password = password_free(userdata.password);
    userdata.app = ov_app_free(userdata.app);
    userdata.io = ov_io_free(userdata.io);
    userdata.loop = ov_event_loop_free(userdata.loop);
    return retval;
}
