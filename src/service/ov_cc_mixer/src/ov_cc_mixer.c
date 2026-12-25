/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_cc_mixer.c
        @author         Markus Töpfer

        @date           2023-01-21


        ------------------------------------------------------------------------
*/

#include <ov_base/ov_convert.h>
#include <ov_io/ov_io.h>
#include <ov_mixer/ov_mixer_app.h>
#include <ov_mixer/ov_mixer_daemon.h>
#include <ov_net/ov_config.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_net/ov_event_loop.h>
#include <ov_os/ov_os.h>
#include <ov_os/ov_os_event_loop.h>
#include <ov_log/ov_log_forward.h>
#include <ov_value/ov_config_log.h>
#include <ov_value/ov_value.h>

#include <getopt.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>

/* Without -c: the config of the packages, or the example config of the
 * source tree, see OV_SERVICE_CONFIG_DIR in makefiles/makefile_const.mk */
#ifdef OV_SERVICE_CONFIG_DIR
#define CONFIG_PATH OV_SERVICE_CONFIG_DIR "/config.yaml"
#else
#define CONFIG_PATH                                                            \
    OPENVOCS_ROOT                                                              \
    "/src/service/config/default_config.yaml"
#endif

/*---------------------------------------------------------------------------*/

static void usage(FILE *out, const char *name) {

    fprintf(out,
            "Usage: %s [-c] CONFIG\n"
            "       %s [-c CONFIG] -h HOST -p PORT [-l PASSWORD_FILE]\n"
            "       %s -v\n\n"
            "  -c, --config   config file (also without -c)\n"
            "  -h, --host     host of the manager of the mixers (TCP)\n"
            "  -p, --port     port of the manager\n"
            "  -l, --login    file of the password to log in at the manager\n"
            "  -v, --version  print the version\n\n"
            "With -h and -p the mixer is used by this manager: without ov_cc, "
            "or with\n-c as daemon of ov_cc, which has its audio settings.\n"
            "Without arguments, %s is used.\n",
            name, name, name, CONFIG_PATH);
}

/*---------------------------------------------------------------------------*/

typedef enum { INPUT_ERROR = -1, INPUT_RUN = 0, INPUT_DONE = 1 } input_result;

/*---------------------------------------------------------------------------*/

static input_result read_user_input(int argc, char **argv, char *host,
                                    uint32_t *port, const char **path,
                                    const char **login) {

    static struct option long_options[] = {
        {"port", required_argument, 0, 'p'},
        {"host", required_argument, 0, 'h'},
        {"version", no_argument, 0, 'v'},
        {"config", required_argument, 0, 'c'},
        {"login", required_argument, 0, 'l'},
        {0, 0, 0, 0}};

    int c = 0;
    optind = 1;

    while (-1 !=
           (c = getopt_long(argc, argv, "p:h:l:c:v", long_options, NULL))) {

        switch (c) {

        case 'h':

            if (strlen(optarg) >= OV_HOST_NAME_MAX) {
                fprintf(stderr, "host too long: %s\n", optarg);
                return INPUT_ERROR;
            }

            snprintf(host, OV_HOST_NAME_MAX, "%s", optarg);
            break;

        case 'v':
            OV_VERSION_PRINT(stderr);
            return INPUT_DONE;

        case 'c':
            *path = optarg;
            break;

        case 'p':

            if (!ov_convert_string_to_uint32(optarg, strlen(optarg), port) ||
                (0 == *port) || (*port > UINT16_MAX)) {
                fprintf(stderr, "invalid port: %s\n", optarg);
                return INPUT_ERROR;
            }
            break;

        case 'l':
            // the password file to log in at the manager
            *login = optarg;
            break;

        default:
            return INPUT_ERROR;
        }
    }

    if ((optind < argc) && !*path)
        *path = argv[optind++];

    if (optind < argc) {
        fprintf(stderr, "unexpected argument: %s\n", argv[optind]);
        return INPUT_ERROR;
    }

    if ((host[0] || *port || *login) && (!host[0] || !*port)) {
        fprintf(stderr, "host and port of the manager required\n");
        return INPUT_ERROR;
    }

    return INPUT_RUN;
}

/*---------------------------------------------------------------------------*/

/* Config of a mixer started by its manager (-h, -p, -l) */
static bool config_from_input(ov_socket_configuration *manager,
                              char path[PATH_MAX], const char *host,
                              uint32_t port, const char *login) {

    if (!host[0])
        return true;

    *manager = (ov_socket_configuration){.type = TCP, .port = port};
    snprintf(manager->host, sizeof(manager->host), "%s", host);

    if (!login)
        return true;

    if (strlen(login) >= PATH_MAX) {
        ov_log_error("path of the password is too long");
        return false;
    }

    snprintf(path, PATH_MAX, "%s", login);
    return true;
}

/*---------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    int retval = EXIT_FAILURE;

    ov_mixer_daemon *daemon = NULL; // of ov_cc, or
    ov_mixer_app *app = NULL;       // of a manager, without ov_cc
    ov_io *io = NULL;
    ov_event_loop *loop = NULL;
    ov_value *config = NULL;

    ov_event_loop_config loop_config = (ov_event_loop_config){
        .max.sockets = ov_socket_get_max_supported_runtime_sockets(0),
        .max.timers = ov_socket_get_max_supported_runtime_sockets(0)};

    const char *path = NULL;
    const char *login = NULL;
    char host[OV_HOST_NAME_MAX] = {0};
    uint32_t port = 0;

    switch (read_user_input(argc, argv, host, &port, &path, &login)) {

    case INPUT_RUN:

        // all log messages are sent to ov_cc, if there is one
        if (path || (0 == host[0])) ov_log_forward_start(argv[0]);
        break;

    case INPUT_DONE:
        retval = EXIT_SUCCESS;
        goto error;

    default:
        usage(stderr, argv[0]);
        goto error;
    }

    // no other process of openvocs (the same user) looks into this one, of
    // a manager as well (its password of the login is in memory)
    ov_os_protect_process();

    if (host[0] && !path) {

        // many of them write to the output of their manager
        config = ov_value_json_decode("{\"log\":{\"systemd\":false,"
                                      "\"file\":\"stdout\","
                                      "\"level\":\"error\"}}");

    } else {

        if (!path)
            path = CONFIG_PATH;

        config = ov_config_load(path);
    }

    if (!config) {
        ov_log_error("Failed to load config from %s", path ? path : "input");
        goto error;
    }

    if (!ov_config_log_from_value(config))
        goto error;

    /* The interface of the network of the loops, of this host: its
     * multicast groups are joined there, not on the one of the routing
     * table (see ov_mc_socket_set_interface) */
    const ov_value *mc_interface =
        ov_value_pointer_get(config, "/multicast/interface");
    if (mc_interface && (!ov_value_is_string(mc_interface) ||
                         !ov_mc_socket_set_interface(
                             ov_value_get_string(mc_interface)))) {
        ov_log_error("multicast/interface is no IPv4 address of an "
                     "interface");
        goto error;
    }

    loop = ov_os_event_loop(loop_config);

    if (!loop) {
        ov_log_error("Failed to create eventloop");
        goto error;
    }

    if (!ov_event_loop_setup_signals(loop))
        goto error;

    ov_io_config io_config = ov_io_config_from_value(config);
    io_config.loop = loop;

    io = ov_io_create(io_config);
    if (!io) {
        ov_log_error("Failed to create io");
        goto error;
    }

    if (host[0] ? (NULL != path) : !ov_value_object_get(config, "mixer")) {

        // the config of the mixer is the one ov_cc has for it
        ov_mixer_daemon_config daemon_config =
            ov_mixer_daemon_config_from_value(config);
        daemon_config.loop = loop;
        daemon_config.io = io;

        if (!config_from_input(&daemon_config.manager, daemon_config.login.path,
                               host, port, login))
            goto error;

        daemon = ov_mixer_daemon_create(daemon_config);

    } else {

        ov_mixer_app_config app_config = ov_mixer_app_config_from_value(config);
        app_config.loop = loop;
        app_config.io = io;

        if (!config_from_input(&app_config.manager, app_config.login.path, host,
                               port, login))
            goto error;

        app = ov_mixer_app_create(app_config);
    }

    if (!daemon && !app) {
        ov_log_error("Failed to create the mixer");
        goto error;
    }

    /*  Run event loop */
    ov_os_systemd_ready(loop);
    loop->run(loop, OV_RUN_MAX);
    ov_os_systemd_stopping(loop);

    retval = EXIT_SUCCESS;

error:

    daemon = ov_mixer_daemon_free(daemon);
    app = ov_mixer_app_free(app);
    io = ov_io_free(io);
    config = ov_value_free(config);
    loop = ov_event_loop_free(loop);

    return retval;
}
