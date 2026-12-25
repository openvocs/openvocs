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
        @file           ov_interconnect_internal.h
        @author         Töpfer, Markus

        @date           2026-01-15

        Private internal declarations shared across the ov_interconnect
        implementation modules (ov_interconnect_core.c,
        ov_interconnect_signaling.c, ov_interconnect_mixer.c,
        ov_interconnect_media.c). Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_internal_h
#define ov_interconnect_internal_h

#include "../include/ov_interconnect.h"
#include "ov_interconnect_dtls_filter.h"
#include "../include/ov_interconnect_loop.h"
#include "../include/ov_interconnect_msg.h"
#include "../include/ov_interconnect_session.h"

#include <math.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_string.h>

#include <ov_auth/ov_auth_throttle.h>
#include <ov_value/ov_value_api.h>
#include <ov_app/ov_app.h>

#include <ov_net/ov_mc_sender.h>
#include <ov_os/ov_os.h>
#include <srtp2/srtp.h>

#include <ov_ice/ov_stun_binding.h>
#include <ov_ice/ov_stun_frame.h>

#include <openssl/crypto.h>

#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define OV_INTERCONNECT_MAGIC_BYTES 0xab21

/* Mixers which closed are started again with one process within this time,
 * whatever the number of connections closed. */
#define IMPL_MIXER_RESPAWN_USEC 1000000

/* The longest time between two starts, if no mixer registers */
#define IMPL_MIXER_RESPAWN_MAX_USEC (60 * 1000000ULL)

/* A mixer process which runs, but is not registered for this time, is ended:
 * another one is started for it then (see mixers_end_silent) */
#define IMPL_MIXER_SILENT_USEC (120 * 1000000ULL)

/* SIGKILL if it still runs this long after SIGTERM */
#define IMPL_MIXER_KILL_USEC (10 * 1000000ULL)

/* Time between a change of the lanes and the messages about it, which are one
 * per mixer for all changes within (e.g. all loops of a connection) */
#define IMPL_IGNORE_USEC 1000

/* Mixers told at once, the next ones after IMPL_IGNORE_BATCH_USEC: with 1024
 * loops a message has 11 kB, all of them at once stop the media meanwhile */
#define IMPL_IGNORE_BATCH 32
#define IMPL_IGNORE_BATCH_USEC (5 * 1000)

/* A mixer which could not be told is told again after */
#define IMPL_IGNORE_RETRY_USEC (1000 * 1000)

/* How often the spare timer looks for what waits without timer */
#define IMPL_SPARE_TIMER_USEC (10 * 1000000ULL)

/*----------------------------------------------------------------------------*/

/* Sessions of a peer at the same time, if nothing else is configured */
#define IMPL_PEER_SESSIONS_DEFAULT 1

/* A loop which is refused to a connection is logged once, then at most once
 * per interval with the number of loops refused without message: a peer may
 * ask for them again and again. */
#define IMPL_REFUSED_LOG_INTERVAL_USEC (10ULL * 1000 * 1000)

/* The same for the loops which exist at one of both instances only, all
 * of a message at once: as many names as these characters are told */
#define IMPL_UNCONNECTED_LOG_INTERVAL_USEC (60ULL * 1000 * 1000)
#define IMPL_UNCONNECTED_NAMES_MAX 300

/*----------------------------------------------------------------------------*/

/* A remote instance as it is configured ("peers"): who it is, and what it
 * is allowed to. Without peers there is one of them, the legacy one: whoever
 * knows the password of the instance, under any name. */
typedef struct Identity {

    char name[OV_INTERCONNECT_INTERFACE_NAME_MAX]; // empty: the legacy one
    char password[OV_INTERCONNECT_PASSWORD_MAX];

    bool legacy;

    ov_dict *loops; // names of the loops allowed, NULL: each loop (legacy)

    uint64_t sessions; // at the same time, at most

    /* The network the media address may be of, in addition to the address
     * of the signaling connection. An IPv4 network has 4 bytes. */
    struct {

        bool set;
        uint8_t address[16];
        size_t length;
        uint8_t prefix; // bits

    } media;

} Identity;

/*----------------------------------------------------------------------------*/

/* What is known of some connection of the signaling socket. It is created
 * with the connection (client role) or the first register (server role) and
 * dropped with the close of the connection: the next connection with the same
 * socket number starts without any state. */
typedef struct Peer {

    bool registered; // remote sent the password of its identity

    /* Who the remote is: the peer it registered as (server role), or the
     * server (client role). Owned by the instance. */
    const Identity *identity;

    /* What this instance adds to the key of the keepalives, sent with
     * connect_media (client role) and used with its response */
    struct {

        bool set;
        uint8_t part[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE];

    } keepalive;

    // the messages of loops refused (ov_interconnect_i_loop_allowed)
    struct {

        uint64_t last_usec;
        uint64_t suppressed;
        bool logged;

    } refused;

    // and those of ov_interconnect_i_unconnected_log
    struct {

        uint64_t last_usec;
        bool logged;

    } unconnected;

    /* Requests this instance sent, which are not answered yet. Some
     * response is used only if its request is outstanding. */
    struct {

        bool reg;
        bool media;
        bool loops;

    } sent;

    // of the signaling, as the remote told it (1: it told none)
    uint32_t version;

} Peer;

/*----------------------------------------------------------------------------*/

struct ov_interconnect {

    uint16_t magic_byte;
    ov_interconnect_config config;

    ov_dtls *dtls;

    bool closing;
    bool dtls_filter_init;

    struct {

        ov_app *signaling;
        ov_app *mixer;
        ov_app *cc;

    } app;

    struct {

        int signaling;
        int media;
        int mixer;
        int cc;

    } socket;

    struct {

        ov_dict *by_signaling;
        ov_dict *by_media_remote;

    } session;

    struct {

        uint32_t timer;
        size_t pending;

        /* Runs of the timer since the last mixer registered: the time to
         * the next run is doubled with each of them, the first one aside
         * (IMPL_MIXER_RESPAWN_MAX_USEC at most) */
        size_t attempts;

    } respawn;

    /* A timer which is there when the event loop has no other one left
     * (ov_interconnect_i_timer_set) */
    uint32_t spare_timer;

    /* Sends to the multicast groups of the loops, one for all of them: whoever
     * mixes tells the frames apart by their SSRC */
    ov_mc_sender sender;
    ov_mc_sender_log not_sent;

    /* The mixers are to be told the SSRCs of the lanes
     * (ov_interconnect_i_lanes_changed) */
    struct {

        uint32_t timer;
        bool retry; // it waits for IMPL_IGNORE_RETRY_USEC

    } ignore;

    ov_dict *loops;
    ov_dict *peers;      // signaling socket -> Peer
    ov_dict *registered; // sockets of the cc socket, which sent the password

    ov_dict *identities; // name -> Identity, empty with the legacy one
    Identity *legacy;    // NULL if peers are configured

    // password of the cc socket, empty: nobody registers there
    char command_password[OV_INTERCONNECT_PASSWORD_MAX];
    ov_auth_throttle *throttle;

    ov_mixer_registry *mixers;

    struct {
        pid_t *pids;
        size_t count;
        size_t capacity;

        /* Index of the first mixer started by the load of loops which is
         * going on. Follows the mixers when the PIDs are compacted. */
        size_t load_start;
    } spawned_mixers;

    /* What is known of the processes of spawned_mixers: some mixer told its
     * PID with its register (mixers_end_silent) */
    struct {

        struct MixerWatch {

            pid_t pid;
            int socket;          // -1: not registered
            uint64_t since_usec; // since then
            uint64_t ended_usec; // SIGTERM was sent, 0: not

        } *items;
        size_t count;

    } watch;

    // absolute path of mixer_process.password, the mixers run elsewhere
    char mixer_login[PATH_MAX];
};

/*----------------------------------------------------------------------------*/
/* Inline utility helpers shared across ov_interconnect modules               */
/*----------------------------------------------------------------------------*/

/* The number of some message is anything, the cast of a double out of the
 * range of the integer is undefined. */
static inline bool json_get_uint(const ov_value *val, uint64_t min,
                                 uint64_t max, uint64_t *out) {

    if (!out || !ov_value_is_number(val))
        return false;

    double d = ov_value_get_number(val);

    if (!isfinite(d) || (d < (double)min) || (d > (double)max))
        return false;

    uint64_t n = (uint64_t)d;

    if ((double)n != d)
        return false;

    *out = n;
    return true;
}

static inline bool path_is_regular_file(const char *path) {

    if (!path || (0 == path[0]))
        return false;

    struct stat st = {0};
    return (0 == stat(path, &st)) && S_ISREG(st.st_mode);
}

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_loop.c                          */
/*----------------------------------------------------------------------------*/

/* Lanes of a loop
 *
 * All frames sent to the multicast group of a loop with one SSRC are one
 * stream for whoever mixes them. The frames of two remotes are two streams,
 * and a remote MUST NOT get its own frames back - and a mixer leaves out the
 * frames of exactly one SSRC.
 *
 * Hence each session has a SSRC, a socket and a mixer of its own for each of
 * its loops: the loop itself is the lane of the first session, each further
 * session gets an additional one for as long as it lives. A lane is a loop
 * with the same name and multicast group. It is found by the loop it belongs
 * to, and freed with it.
 *
 * The SSRC a remote is told and gets is the one of the loop, for each
 * session.
 *
 * Loops may be merged (ov_merge): the frames of a lane come to the mixer of
 * another loop then, with their SSRC. If both are lanes of one session it
 * would send them back to the remote they came from, and with a merge at both
 * sides they go round for ever. Hence each mixer is told the SSRCs of all
 * lanes of the session (ov_mixer_msg_ignore), and mixes none of them. The
 * ones of other sessions are mixed: one remote hears the other one. */

/* Lanes of one loop, i.e. sessions which use it at the same time */
#define IMPL_LOOP_LANES_MAX 64

/* The lane of the session, NULL if it has none. A loop which is not used by
 * a session becomes the lane of this one. */
ov_interconnect_loop *
ov_interconnect_i_loop_get_lane(ov_interconnect_loop *self,
                                const ov_interconnect_session *session);

/* Create the lane of a session which has none. */
ov_interconnect_loop *
ov_interconnect_i_loop_add_lane(ov_interconnect_loop *self,
                                const ov_interconnect_session *session);

/* The session does not use the loop any more. Returns its lane, if it was an
 * additional one: it is not part of the loop any more and to be freed
 * by the caller. */
ov_interconnect_loop *
ov_interconnect_i_loop_release_lane(ov_interconnect_loop *self,
                                    const ov_interconnect_session *session);

/* The first additional lane of a loop, or the next one of a lane */
ov_interconnect_loop *
ov_interconnect_i_loop_next_lane(const ov_interconnect_loop *self);

/* self replaces the loop from: it takes over the sessions, lanes and bridges. */
void ov_interconnect_i_loop_take_lanes(ov_interconnect_loop *self,
                                       ov_interconnect_loop *from);

ov_socket_configuration
ov_interconnect_i_loop_get_multicast(const ov_interconnect_loop *self);

/* The loop name has another address: the bridge of self to it, if there is one */
void ov_interconnect_i_loop_bridge_moved(ov_interconnect_loop *self,
                                         const char *name,
                                         ov_socket_configuration socket);

/* The session which uses the lane, NULL if none does */
const ov_interconnect_session *
ov_interconnect_i_loop_get_session(const ov_interconnect_loop *self);

/* Which SSRCs the mixer of the lane was told to ignore last: a fingerprint,
 * 0 for none. A mixer which is assigned was told none. */
uint64_t ov_interconnect_i_loop_get_ignored(const ov_interconnect_loop *self);
void ov_interconnect_i_loop_set_ignored(ov_interconnect_loop *self,
                                        uint64_t fingerprint);

/* Choose another SSRC. Only before the SSRC is used. */
void ov_interconnect_i_loop_new_ssrc(ov_interconnect_loop *self);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_core.c                          */
/*----------------------------------------------------------------------------*/

/* Call function for each loop of the dict, then for each additional lane. The
 * lanes MUST NOT be changed within. */
bool ov_interconnect_i_for_each_lane(ov_dict *loops, void *data,
                                     bool (*function)(const void *key,
                                                      void *loop, void *data));

/* As ov_event_loop_timer_set. If the event loop has no timer left, the spare
 * one of the instance is given back for it. */
uint32_t ov_interconnect_i_timer_set(ov_interconnect *self, uint64_t usec,
                                     void *data,
                                     bool (*callback)(uint32_t id, void *data));

/* Hold a spare timer (again). While it is there, it sets now and then what
 * waits without a timer: the start of mixers, and the sockets of loops. */
void ov_interconnect_i_spare_timer(ov_interconnect *self);

/* Some session has other lanes than before: the mixers concerned are told the
 * SSRCs soon (IMPL_IGNORE_USEC). It may be called more than once, and for
 * nothing: a mixer which knows them already gets no message. */
void ov_interconnect_i_lanes_changed(ov_interconnect *self);

/* The mixers which do not know the SSRCs of their session are told them now,
 * IMPL_IGNORE_BATCH of them, and the next ones by a timer. */
void ov_interconnect_i_ignore_update(ov_interconnect *self);

/* The mixer of lane was acquired: it is told the SSRCs of its session at once,
 * before it joins the loop */
void ov_interconnect_i_ignore_lane(ov_interconnect *self,
                                   ov_interconnect_loop *lane);

/* The socket of a loop which waits to be set, but has no timer for it */
void ov_interconnect_i_loop_register_pending(ov_interconnect_loop *self);

/* The lane of the session for the loop name, with create it is created if the
 * session has none. NULL if there is none. */
ov_interconnect_loop *
ov_interconnect_i_get_lane(ov_interconnect *self,
                           const ov_interconnect_session *session,
                           const char *name, bool create);

/* The session ends: none of the loops is used by it any more. */
void ov_interconnect_i_release_lanes(ov_interconnect *self,
                                     const ov_interconnect_session *session);


ov_interconnect_session *
ov_interconnect_i_get_session_by_media_remote(ov_interconnect *self,
                                              ov_socket_data *remote);
ov_interconnect_session *
ov_interconnect_i_get_session_by_signaling_socket(ov_interconnect *self,
                                                  int socket);
bool ov_interconnect_i_drop_session_by_signaling_socket(ov_interconnect *self,
                                                        int socket);
Peer *ov_interconnect_i_peer_get(ov_interconnect *self, int socket);
Peer *ov_interconnect_i_peer_create(ov_interconnect *self, int socket);
bool ov_interconnect_i_peer_is_registered(ov_interconnect *self, int socket);

/* The password of the cc socket */
bool ov_interconnect_i_password_is_valid(const ov_interconnect *self,
                                         const char *pass);

/* The identity of the remote which registers with name and pass, NULL if
 * there is none with that name and password. */
const Identity *ov_interconnect_i_authenticate(const ov_interconnect *self,
                                               const char *name,
                                               const char *pass);

/* The server of the client role: the only identity there is */
const Identity *ov_interconnect_i_server_identity(const ov_interconnect *self);

void *ov_interconnect_i_identity_free(void *identity);

/* Whether the remote of the connection may be connected with the loop name.
 * A loop which is refused is logged (IMPL_REFUSED_LOG_INTERVAL_USEC). */
bool ov_interconnect_i_loop_allowed(Peer *peer, int socket, const char *name);

/* Loops which are not connected, as they are not configured at both sides: the
 * name of one is misspelled, or it is missing. Nothing else tells of it, the
 * session is up. The remote is not told, as with a loop it may not have. */
typedef struct {

    size_t count;
    char names[IMPL_UNCONNECTED_NAMES_MAX]; // the first ones

} Unconnected;

void ov_interconnect_i_unconnected_add(Unconnected *loops, const char *name);

/* The loops of this instance the remote was asked for, which it did not
 * connect with the session (client role) */
void ov_interconnect_i_unconnected_find(ov_interconnect *self, const Peer *peer,
                                        const ov_interconnect_session *session,
                                        Unconnected *loops);

/* Logs them, if there are any and nothing was logged for this connection within
 * IMPL_UNCONNECTED_LOG_INTERVAL_USEC. reason: which instance has
 * them not.
 * @returns true if they were logged */
bool ov_interconnect_i_unconnected_log(Peer *peer, int socket,
                                       const char *reason,
                                       const Unconnected *loops);

/* Whether the identity may have one more session. If not, its sessions are
 * probed: one whose remote is gone ends within seconds (see
 * ov_interconnect_session_i_probe). */
bool ov_interconnect_i_session_allowed(ov_interconnect *self,
                                       const Identity *identity);

/* Whether a remote whose signaling connection comes from signaling may tell
 * the media address host: the same address, or one of the media network of
 * its identity. Never a multicast, broadcast or unspecified address, and a
 * loopback address only for a signaling connection of this host. */
bool ov_interconnect_i_media_address_allowed(const Identity *identity,
                                             const ov_socket_data *signaling,
                                             const char *host);
ov_interconnect_session *
ov_interconnect_i_session_create(ov_interconnect *self,
                                 ov_interconnect_session_config config,
                                 int socket);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_signaling.c                     */
/*----------------------------------------------------------------------------*/

void ov_interconnect_i_cb_cc_close(void *userdata, int socket);
void ov_interconnect_i_cb_signaling_close(void *userdata, int socket);
void ov_interconnect_i_cb_signaling_connected(void *userdata, int socket);

void ov_interconnect_i_event_cc_register(void *userdata, const char *event_name,
                                         int socket, const ov_value *input);
void ov_interconnect_i_event_cc_restart(void *userdata, const char *event_name,
                                        int socket, const ov_value *input);
void ov_interconnect_i_event_cc_loop(void *userdata, const char *event_name,
                                     int socket, const ov_value *input);

void ov_interconnect_i_event_signaling_register(void *userdata,
                                                const char *event_name,
                                                int socket,
                                                const ov_value *input);
void ov_interconnect_i_event_signaling_connect_media(void *userdata,
                                                     const char *event_name,
                                                     int socket,
                                                     const ov_value *input);
void ov_interconnect_i_event_signaling_connect_loops(void *userdata,
                                                     const char *name,
                                                     int socket,
                                                     const ov_value *input);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_mixer.c                         */
/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_mixer_register(void *userdata,
                                            const char *event_name, int socket,
                                            const ov_value *input);
void ov_interconnect_i_event_mixer_acquire(void *userdata,
                                           const char *event_name, int socket,
                                           const ov_value *input);
void ov_interconnect_i_event_mixer_join(void *userdata, const char *event_name,
                                        int socket, const ov_value *input);
bool ov_interconnect_i_mixer_spawn(ov_interconnect *self);
void ov_interconnect_i_mixer_stop_from(ov_interconnect *self,
                                       size_t start_index);
void ov_interconnect_i_mixer_stop_all(ov_interconnect *self);
void ov_interconnect_i_cb_mixer_close(void *userdata, int socket);

/* To be called whenever a mixer MAY be missing. As long as fewer mixers are
 * registered than there are lanes, a timer starts the ones whose process is
 * gone, one for each run, with a growing interval if no mixer registers. Never
 * more processes than lanes. Nothing is done if the mixers are not started
 * by this instance (mixer_process.disabled). */
void ov_interconnect_i_mixer_supervise(ov_interconnect *self);

/* Start what is missing at once, as ov_interconnect_load_loops does, unless
 * the mixers fail: the rest is up to ov_interconnect_i_mixer_supervise. */
void ov_interconnect_i_mixer_start_missing(ov_interconnect *self);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_media.c                         */
/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_io_external_media(int socket, uint8_t events,
                                         void *userdata);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_internal_h */
