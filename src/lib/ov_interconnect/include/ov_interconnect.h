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
        @file           ov_interconnect.h
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_h
#define ov_interconnect_h

#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>

#include <ov_io/ov_io.h>
#include <ov_loop/ov_mixer_msg.h>
#include <ov_loop/ov_mixer_registry.h>

#include <ov_encryption/ov_dtls.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Maximum length of an interconnect interface name, including NUL. */
#define OV_INTERCONNECT_INTERFACE_NAME_MAX 255
/** Maximum length of an interconnect password, including NUL. */
#define OV_INTERCONNECT_PASSWORD_MAX 255
/** Remote instances (peers) of one instance. */
#define OV_INTERCONNECT_PEERS_MAX 64
/** Size of the key of the keepalives of a session (STUN
 * MESSAGE-INTEGRITY), and of the part each instance adds to it. */
#define OV_INTERCONNECT_KEEPALIVE_KEY_SIZE 32
/** Default audio codec negotiated for interconnect media sessions. */
#define OV_INTERCONNECT_DEFAULT_CODEC "opus/48000/2"

/** The mixer process an instance starts for each of its loops, if nothing
 * else is configured. */
#define OV_INTERCONNECT_MIXER_BINARY "/usr/bin/ov_cc_mixer"

/*----------------------------------------------------------------------------*/

/** Opaque handle representing an interconnect instance. */
typedef struct ov_interconnect ov_interconnect;

/*----------------------------------------------------------------------------*/

#include "ov_interconnect_loop.h"
#include "ov_interconnect_session.h"

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_interconnect instance. */
typedef struct ov_interconnect_config {

    ov_event_loop *loop; /**< Event loop driving timers and I/O. */
    ov_io *io;           /**< I/O manager handling TLS and TCP connections. */

    ov_io_socket_config cc; /**< Optional command-and-control socket config. */

    /* Name of this instance and the password shared by all instances,
     * both as terminated strings (at most MAX - 1 characters).
     *
     * DEPRECATED password: used only without peers. Whoever knows it is
     * one anonymous peer then, of any name, which gets each loop - and it
     * is the password of the cc socket as well, unless command.password
     * is set. A warning is logged for both. It is kept in the clear,
     * within the config file as well as within the process. */

    char name[OV_INTERCONNECT_INTERFACE_NAME_MAX]; /**< Instance name. */
    char password[OV_INTERCONNECT_PASSWORD_MAX];   /**< Shared auth password. */

    /** The remote instances, each with a name and a password of its own:
     *
     * JSON: "peers" : { "<name>" : {
     *           "password" : { "path" : "<path>" },
     *           "loops"    : [ "<loop name>", ... ],
     *           "sessions" : number,
     *           "media"    : "<ip>" or "<ip>/<prefix length>" } }
     *
     * name: the name the remote instance is configured with. The client
     * role sends its own name and the password with its register, the
     * server role looks up the peer of that name and compares the
     * password. The client role has exactly one peer, its server. A
     * register which fails, also a second one of a connection which is
     * registered, ends the registration and the session (media, SRTP) of
     * that connection.
     *
     * password: file with the password in its first line (REQUIRED), the
     * same at both instances and of no other peer.
     *
     * loops: the loops connected with this peer (REQUIRED, MAY be empty).
     * Any other loop the peer asks for is left out as a loop which is not
     * configured.
     *
     * sessions: sessions of this peer at the same time, i.e. connections
     * with media and so mixers of their own (default 1, at most 64).
     *
     * media: the peer MAY tell a media address within this network. By
     * default the media address MUST be the address its signaling
     * connection comes from.
     *
     * The value is NOT owned and only read by ov_interconnect_create: it
     * MUST be valid until the instance is created
     * (ov_interconnect_config_from_value points into its input). */
    const ov_value *peers;

    struct {

        /** File with the password of the cc socket in its first line
         * (ov_interconnect_command). No password of a peer.
         *
         * JSON: "command" : { "password" : { "path" : "<path>" } } */
        char password[PATH_MAX];

    } command; /**< Login at the cc socket. */

    struct {

        /** True to connect as client to remote signaling; false to listen.
         *
         * The signaling socket SHOULD be of type TLS (a warning is logged
         * otherwise): the listener uses the certificates of the domains
         * of the io (ov_io_config.domain.path), the client role verifies
         * the server with tls.client and is refused without a CA. */
        bool client;
        ov_socket_configuration signaling; /**< Signaling socket configuration. */
        ov_socket_configuration media;     /**< External media UDP socket. */
        ov_socket_configuration internal;  /**< Internal mixer RTP interface. */

        /** Listener for the mixer processes of this instance. A mixer is
         * accepted only if it connects from this host (loopback, or the
         * address the socket listens at), and only after it logged in
         * with the password of mixer_process.password (broker_login). */
        ov_socket_configuration mixer;

        /** Optional listener for ov_interconnect_command (TCP, or TLS with
         * the domains of the io). No socket without a host. It requires
         * command.password (or the deprecated password).
         *
         * NOTE with TCP the password is sent in the clear, use some local
         * address. */
        ov_socket_configuration cc;

    } socket; /**< Socket configurations for signaling, media, mixers, and cc. */

    struct {

        /* Binary started for each loop, and for each session which uses
         * a loop in addition to another one (server role with several
         * clients: each one gets a mix without its own audio). Started
         * again if the process ended, at most one process a second, and
         * with a growing interval (60 seconds at most) if none registers.
         * Default OV_INTERCONNECT_MIXER_BINARY.
         *
         * JSON: "mixer_process" : { "binary" : "<path>", "disabled" : bool,
         *                            "password" : { "path" : "<path>" } }
         *
         * The binary MUST be executable unless disabled: the instance is
         * not created otherwise, as it would run without any mixer. A
         * relative path is relative to the working directory at create.
         *
         * disabled: no process is started at all, whoever uses the
         * instance starts the mixers (e.g. some test), as many as needed.
         * A session without mixer gets no audio.
         *
         * password: file with the password each mixer logs in with
         * (REQUIRED). The processes started get its absolute path (-l). */

        char binary[PATH_MAX];   /**< Path to the mixer executable binary. */
        bool disabled;           /**< Disable automatic mixer process spawning. */
        char password[PATH_MAX]; /**< Path to the mixer login password file. */

        /** Config file the processes started get (-c) to connect to
         * ov_cc: for their audio settings, and to send their log messages.
         * Relative paths within are relative to the working directory of the
         * instance. Empty: no connection. Not read from JSON. */
        char control[PATH_MAX];

    } mixer_process; /**< Managed mixer process configuration. */

    struct {

        /** Path of the domain configs with the certificates of the
         * listener. NOT used by the instance itself: the certificates
         * are loaded by the io, whoever creates the io sets
         * ov_io_config.domain.path with it (see ov_cc_interconnect). */
        char domains[PATH_MAX];

        struct {

            char domain[PATH_MAX]; /**< Hostname to use in TLS handshake. */
            struct {

                char file[PATH_MAX]; /**< Path to CA verification file. */
                char path[PATH_MAX]; /**< Path to CA verification directory. */

            } ca; /**< CA verification settings for TLS client. */

        } client; /**< TLS client verification configuration. */

    } tls; /**< TLS configuration for signaling connections. */

    uint64_t volume; /**< Loop volume percent (0..100, default 100 from JSON). */
    /** DTLS/SRTP encryption of the media sessions. Ignored:
     * ov_interconnect_create always encrypts, a config cannot switch it
     * off. */
    bool encryption;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    /** Config "require_signed_keepalive" (default true, of
     * ov_interconnect_config_from_value): a peer which sends no part of the
     * keepalive key (an instance before 4.5.7) is refused at connect_media.
     * false: its session runs with unsigned keepalives and a warning. */
    bool require_signed_keepalive;

    struct {

        /** Microseconds between two STUN keepalives of a session, 0 for the
         * default of 30 seconds (300 in former versions). A session is
         * set up again
         * if 4 of them are not answered, with the default 150 seconds
         * after the last answer. The remote may have another interval. */
        uint64_t keepalive_trigger_usec;

    } limits; /**< Timing limits for interconnect sessions. */

    /** DTLS context configuration for media sessions. The client role verifies
     * the server with its CA: without one each handshake fails, an error is
     * logged by ov_interconnect_create. */
    ov_dtls_config dtls;

    ov_mixer_config mixer; /**< Audio mixer configuration parameters. */

    /** Send mixer to each mixer (JSON: if there is "mixer"), false: they keep
     * the settings of their own. */
    bool mixer_configure;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_interconnect_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new interconnect instance with the given configuration. */
ov_interconnect *ov_interconnect_create(ov_interconnect_config config);
/** Free an interconnect instance and release all associated resources. */
ov_interconnect *ov_interconnect_free(ov_interconnect *self);
/** Cast a generic pointer to an ov_interconnect instance if valid. */
ov_interconnect *ov_interconnect_cast(const void *data);

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Reads the config of "interconnect" of val (or of val itself).
 *
 *  Whatever is configured, but invalid (some string which is too long, some
 *  socket which is no socket config, some number out of its range), is
 *  logged and returns an empty config: ov_interconnect_create fails with
 *  it. loop and io are to be set by the caller.
 */
ov_interconnect_config
ov_interconnect_config_from_value(const ov_value *val);

/*----------------------------------------------------------------------------*/

/**
 *  Loads the loops of "/interconnect/loops" of val, an object of
 *  `"<loop name>" : { "host" : "<multicast ip>", "port" : <port> }`, and
 *  starts one mixer process for each loop (see mixer_process of the
 *  config). No loops within val is no error.
 *
 *  A client with more loops for its server than a session has
 *  (OV_INTERCONNECT_SESSION_LOOPS_MAX) is an error, nothing is loaded.
 */
bool ov_interconnect_load_loops(ov_interconnect *self,
                                const ov_value *val);

/*----------------------------------------------------------------------------*/

/** Close and unregister the mixer connection on the given socket. */
bool ov_interconnect_drop_mixer(ov_interconnect *self, int socket);

/*----------------------------------------------------------------------------*/

/** Acquire an available mixer from the registry for the named loop. */
ov_mixer_data ov_interconnect_assign_mixer(ov_interconnect *self,
                                           const char *name);

/*----------------------------------------------------------------------------*/

/** Send an acquire-mixer message to configure forwarding for a mixer. */
bool ov_interconnect_send_aquire_mixer(ov_interconnect *self,
                                       ov_mixer_data data,
                                       ov_mixer_forward forward);

/*
 *      ------------------------------------------------------------------------
 *
 *      IO FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Forward an RTP frame received from a local loop to all active sessions. */
bool ov_interconnect_loop_io(ov_interconnect *self, ov_interconnect_loop *loop,
                             uint8_t *buffer, size_t size);

/** Notify the interconnect that SRTP is ready on a session to connect loops. */
bool ov_interconnect_srtp_ready(ov_interconnect *self,
                                ov_interconnect_session *session);

/*
 *      ------------------------------------------------------------------------
 *
 *      GET FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Return the external media UDP socket descriptor, or -1 on error. */
int ov_interconnect_get_media_socket(const ov_interconnect *self);

/** Look up a configured interconnect loop by name, or return NULL. */
const ov_interconnect_loop *
ov_interconnect_get_loop(const ov_interconnect *self, const char *name);

/** Return the configured default loop volume percentage (0..100). */
uint64_t ov_interconnect_get_volume(const ov_interconnect *self);

/** Return true if DTLS/SRTP encryption is enabled for this interconnect. */
bool ov_interconnect_is_encrypted(const ov_interconnect *self);

/**
 *  Drops the session of the signaling socket and closes the signaling
 *  connection. The session, which calls this, is freed when the function
 *  returns.
 */
bool ov_interconnect_reset_session(ov_interconnect *self, const char *id,
                                   int socket);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_h */
