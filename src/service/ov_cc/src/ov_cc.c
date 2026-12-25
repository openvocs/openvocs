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
        @file           ov_cc.c
        @author         Markus Töpfer
        @date           2026-12-12


        ------------------------------------------------------------------------
*/

#include <ov_arch/ov_arch_memory.h>

#include <ov_net/ov_config.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_log/ov_log_forward.h>
#include <ov_value/ov_config_log.h>
#include <ov_value/ov_value.h>
#include <ov_os/ov_os.h>
#include <ov_os/ov_os_event_loop.h>

#include <ov_io/ov_io.h>

#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_vocs_db/ov_vocs_db_persistance.h>

#include <ov_core/ov_core.h>

#include <stdlib.h>

/* Without -c: the config of the packages, or the example config of the
 * source tree, see OV_SERVICE_CONFIG_DIR in makefiles/makefile_const.mk */
#ifdef OV_SERVICE_CONFIG_DIR
#define CONFIG_PATH OV_SERVICE_CONFIG_DIR "/ov_cc/config.json"
#else
#define CONFIG_PATH                                                            \
    OPENVOCS_ROOT                                                              \
    "/src/service/ov_cc/config/default_config.yaml"
#endif

/*---------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    int retval = EXIT_FAILURE;

    ov_event_loop *loop = NULL;
    ov_value *config = NULL;
    ov_vocs_db *db = NULL;
    ov_vocs_db_persistance *db_persistance = NULL;
    ov_io *io = NULL;
    ov_core *control = NULL;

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

    // kept together with the ones of the daemons, see ov_core_log.h
    ov_log_forward_start(argv[0]);

    // no other process of openvocs (the same user) looks into this one

    ov_os_protect_process();

    config = ov_config_load(path);
    if (!config) {
        ov_log_error("Failed to load config from %s", path);
        goto error;
    } else {
        ov_log_debug("Config load from PATH %s", path);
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

    const char *domain = ov_value_get_string(ov_value_object_get(
        ov_value_object_get(config, "control"), OV_KEY_DOMAIN));

    if (!domain) {
        ov_log_error("No domain input to enable control module");
        goto error;
    }

    ov_io_config io_config = ov_io_config_from_value(config);
    io_config.loop = loop;

    io_config = ov_core_io_config(io_config);

    io = ov_io_create(io_config);

    if (!io)
        goto error;

    ov_vocs_db_config db_config = ov_vocs_db_config_from_value(config);

    db = ov_vocs_db_create(db_config);
    if (!db) {
        ov_log_error("Failed to create db");
        goto error;
    }

    ov_vocs_db_persistance_config db_persistance_config =
        ov_vocs_db_persistance_config_from_value(config);

    db_persistance_config.db = db;
    db_persistance_config.loop = loop;
    db_persistance = ov_vocs_db_persistance_create(db_persistance_config);
    if (!db_persistance) {
        ov_log_error("Failed to create db_persistance");
        goto error;
    }

    /* Not with an empty DB instead of one which cannot be loaded: nobody
     * could log in. Nothing saved yet (the first start) is no error. */
    ov_vocs_db_load_result loaded = ov_vocs_db_persistance_load(db_persistance);

    // (nor without the state: it holds the authenticators of the users)
    if ((OV_VOCS_DB_LOAD_FAILED == loaded) ||
        (OV_VOCS_DB_LOAD_NO_STATE == loaded)) {
        ov_log_error("Failed to load the DB - not started.");
        goto error;
    }

    if (OV_VOCS_DB_LOAD_EMPTY == loaded)
        ov_log_warning("No DB at %s - started without users",
                       db_persistance_config.path);

    if (!ov_vocs_db_set_persistance(db, db_persistance))
        goto error;

    ov_core_config control_config = ov_core_config_from_value(config);
    control_config.loop = loop;
    control_config.io = io;
    control_config.db = db;
    control_config.persistance = db_persistance;

    control = ov_core_create(control_config);

    // the copy of the bind password is ours to wipe, see ov_core_create
    ov_arch_explicit_bzero(control_config.ldap.config.pass,
                           sizeof(control_config.ldap.config.pass));

    // and the one of the config, kept for the run (nothing reads it again)
    ov_core_config_wipe_secrets(config);

    if (!control) {
        ov_log_error("Failed to create control");
        goto error;
    }

    if (!ov_core_set_webauthn_relying_party(control, config)) {
        ov_log_error("webauthn: invalid rp_id or allowed_origins");
        goto error;
    }

    ov_io_https_config https_config = ov_io_https_config_from_value(config);
    https_config.callbacks.userdata = control;
    https_config.callbacks.close = ov_core_get_close_callback(control);

    int webserver = ov_io_open_https(io, https_config);
    if (-1 == webserver){
        ov_log_error("Failed to create Webserver.");
        goto error;
    }

    if (!ov_core_enable_websocket_events(
        control, 
        domain,
        "/")) goto error;


    /*  Run event loop */
    ov_os_systemd_ready(loop);
    loop->run(loop, OV_RUN_MAX);
    ov_os_systemd_stopping(loop);

    retval = EXIT_SUCCESS;

error:

    if (io && control)
        ov_io_close_userdata(io, control);
    control = ov_core_free(control);
    io = ov_io_free(io);
    ov_core_config_wipe_secrets(config); // (if it failed before)
    config = ov_value_free(config);
    if (db)
        ov_vocs_db_set_persistance(db, NULL);
    db_persistance = ov_vocs_db_persistance_free(db_persistance);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);

    return retval;
}
