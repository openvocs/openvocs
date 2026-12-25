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
        @file           ov_interconnect_daemon.h
        @author         Markus Töpfer
        @date           2026-12-13

        ov_interconnect as a daemon of ov_core: it logs in there and
        registers with type "interconnect" (see ov_core_client.h). The
        interconnect is started with the configuration the control has for it,
        not before:

            "response" : {
                "interconnect" : {
                    see ov_interconnect_config_from_value,
                    "loops" : see ov_interconnect_load_loops
                }
            }

        "io" (see ov_io_config_from_value) is optional: the directory of the
        domains is "tls/domains" of the interconnect without.

        Files named there are the ones of the host of the interconnect.
        "plaintext" is taken from the local config file only
        ("control/service/plaintext"), never from the configuration of the
        control.

        Once started the interconnect is kept if the connection to the control
        is lost. It is started again with its mixers if the control answers
        with another config, and kept otherwise, also if there is none any
        more.

        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_daemon_h
#define ov_interconnect_daemon_h

#include <ov_app/ov_core_client.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>

#include <limits.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Directory of the password files a control may name for the login of the
 * mixers (mixer_process/password/path). Any other file named by the control
 * is refused. */
#ifndef OV_INTERCONNECT_DAEMON_PASSWORD_DIR
#define OV_INTERCONNECT_DAEMON_PASSWORD_DIR "/etc/openvocs/services/"
#endif

/** Type of the daemon within the register message. */
#define OV_INTERCONNECT_DAEMON_TYPE "interconnect"

/** Opaque daemon instance. */
typedef struct ov_interconnect_daemon ov_interconnect_daemon;

/** Configuration of ov_interconnect_daemon_create. */
typedef struct ov_interconnect_daemon_config {

    /** Event loop of the daemon, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connection to the control, left to the caller (required).
     * The interconnect gets one of its own, with the domains configured. */
    ov_io *io;

    /** Connection to the control: loop, io, type and callback are set by the
     * daemon. */
    ov_core_client_config control;

    /** Config file with "control", which the mixers started are given to
     * connect to the control as well (see ov_interconnect_config.
     * mixer_process.control). Empty: they have no connection to it. */
    char path[PATH_MAX];

    struct {

        /** Local-only mixer executable binary (config "mixer_process"/"binary"),
         * empty: OV_INTERCONNECT_MIXER_BINARY. Remote config from ov_cc cannot
         * override this path. */
        char binary[PATH_MAX];

    } mixer_process; /**< Local mixer process overrides. */

    /** Local config "control/service/plaintext": passwords over TCP at hosts
     * other than loopback addresses are allowed (see ov_interconnect_config.
     * plaintext). "plaintext" of the configuration of the control is
     * ignored: it must not make the interconnect send a password in the
     * clear to a host of its choice. */
    bool plaintext;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_interconnect_daemon_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a daemon and start to connect to the control, which does not need
    to be there yet. To be called on the event loop thread.

    @returns NULL on error, e.g. if the password cannot be read
*/
ov_interconnect_daemon *
ov_interconnect_daemon_create(ov_interconnect_daemon_config config);

/**
    Close the connections and free the daemon with its interconnect. To be
    called on the event loop thread.
    @returns NULL on success, self if self is no daemon, or still in use
*/
ov_interconnect_daemon *
ov_interconnect_daemon_free(ov_interconnect_daemon *self);

/** data as ov_interconnect_daemon, NULL if it is none. */
ov_interconnect_daemon *ov_interconnect_daemon_cast(const void *data);

/**
    Read the config from input ("control" or the top level), see
    ov_core_client_config_from_value, with mixer_process/binary and
    service/plaintext. loop, io and path are left to the caller.
*/
ov_interconnect_daemon_config
ov_interconnect_daemon_config_from_value(const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_daemon_h */
