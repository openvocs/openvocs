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
        @file           ov_cc_ice_proxy.c
        @author         Markus Töpfer

        @date           2023-01-23


        ------------------------------------------------------------------------
*/

#include <ov_net/ov_config.h>
#include <ov_log/ov_log_forward.h>
#include <ov_value/ov_config_log.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_os/ov_os_event_loop.h>
#include <ov_io/ov_io.h>

#include <ov_ice_proxy/ov_ice_proxy_vocs_daemon.h>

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

int main(int argc, char **argv) {

    int retval = EXIT_FAILURE;

    ov_ice_proxy_vocs_daemon *daemon = NULL;
    ov_event_loop *loop = NULL;
    ov_value *json_config = NULL;
    ov_io *io = NULL;

    ov_event_loop_config loop_config = (ov_event_loop_config){
        .max.sockets = ov_socket_get_max_supported_runtime_sockets(0),
        .max.timers = ov_socket_get_max_supported_runtime_sockets(0)};

    const char *path = ov_config_path_from_command_line(argc, argv);

    // -v: the version was all that was asked for
    if (path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    // e.g. -C for -c: not with the default config instead of the one meant
    if (path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!path)
        path = CONFIG_PATH;

    // all log messages are sent to ov_cc
    ov_log_forward_start(argv[0]);

    json_config = ov_config_load(path);
    if (!json_config) {
        ov_log_error("Failed to load config from %s", path);
        goto error;
    } else {
        ov_log_debug("Config load from PATH %s", path);
    }

    if (!ov_config_log_from_value(json_config))
        goto error;

    loop = ov_os_event_loop(loop_config);

    if (!loop) {
        ov_log_error("Failed to create eventloop");
        goto error;
    }

    if (!ov_event_loop_setup_signals(loop))
        goto error;

    ov_io_config io_config = ov_io_config_from_value(json_config);
    io_config.loop = loop;

    io = ov_io_create(io_config);

    if (!io)
        goto error;

    // the config of the proxy is the one ov_cc has for it
    ov_ice_proxy_vocs_daemon_config daemon_config =
        ov_ice_proxy_vocs_daemon_config_from_value(json_config);

    daemon_config.loop = loop;
    daemon_config.io = io;

    daemon = ov_ice_proxy_vocs_daemon_create(daemon_config);
    if (!daemon) {
        ov_log_error("Failed to create the ICE proxy");
        goto error;
    }

    /*  Run event loop */
    loop->run(loop, OV_RUN_MAX);

    retval = EXIT_SUCCESS;

error:

    // before its io: it sends its last log messages
    daemon = ov_ice_proxy_vocs_daemon_free(daemon);
    io = ov_io_free(io);
    json_config = ov_value_free(json_config);
    loop = ov_event_loop_free(loop);

    return retval;
}
