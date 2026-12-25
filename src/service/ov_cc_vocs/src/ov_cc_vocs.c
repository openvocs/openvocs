/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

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
        @file           ov_cc_vocs.c
        @author         Markus Töpfer
        @date           2026-12-12

        Service of ov_vocs: a daemon which registers itself as "vocs" at
        ov_cc.

        ------------------------------------------------------------------------
*/

#include <ov_net/ov_config.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_log/ov_log_forward.h>
#include <ov_value/ov_config_log.h>
#include <ov_value/ov_value.h>
#include <ov_os/ov_os.h>
#include <ov_os/ov_os_event_loop.h>

#include <ov_io/ov_io.h>

#include <ov_vocs/ov_vocs.h>

#include <stdlib.h>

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

    ov_event_loop *loop = NULL;
    ov_value *config = NULL;
    ov_io *io = NULL;
    ov_vocs *vocs = NULL;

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

    // no other process of openvocs (the same user) looks into this one

    ov_os_protect_process();

    config = ov_config_load(path);
    if (!config) {
        ov_log_error("Failed to load config from %s", path);
        goto error;
    }

    if (!ov_config_log_from_value(config))
        goto error;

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

    ov_vocs_config vocs_config = ov_vocs_config_from_value(config);
    vocs_config.loop = loop;
    vocs_config.io = io;

    vocs = ov_vocs_create(vocs_config);
    if (!vocs) {
        ov_log_error("Failed to create vocs");
        goto error;
    }

    /*  Run event loop */
    ov_os_systemd_ready(loop);
    loop->run(loop, OV_RUN_MAX);
    ov_os_systemd_stopping(loop);

    retval = EXIT_SUCCESS;

error:

    vocs = ov_vocs_free(vocs);
    io = ov_io_free(io);
    config = ov_value_free(config);
    loop = ov_event_loop_free(loop);

    return retval;
}
