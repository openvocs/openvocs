/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_loop.h
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-12-17

        @ingroup        ov_event_loop

        @brief          Definition of a standard eventloop interface
                        for ov_ development

                        This eventloop interface defines an eventloop able
                        to handle timer based, as well as socket IO based
                        event handling. Precision and performance of the
                        eventloop is dependent on the implementation.

                        Event loops also handle signals - BUT: This will
                        only work properly if there is only one event loop
                        per process!

                        Eventloops MUST be configurable with a maximum amount
                        of supported timers, as well as a maximum amount of
                        supported sockets.

                        NOTE for STREAM based sockets, each connection will
                        make use of one socket. So this eventloop configuration
                        will define the capacity of the "server" or "service".

                        The default eventloop implementation is POSIX based
                        without external dependencies.

                        The default timer implementation will deliver timer
                        events inline and multiplexed with IO. If you need
                        some realtime clock based timer events the default
                        implementation is NOT the way to go.

                        This header defines the interface, as well as the
                        interface tests for ov_ eventloops.

                        NOTE: no constructor of a loop touches signals.
                        The application calls
                        `ov_event_loop_setup_signals()` once for the loop
                        it runs (the main functions of the services do),
                        as the signal handlers are the ones of the process.

        ------------------------------------------------------------------------
*/
#ifndef ov_event_loop_h
#define ov_event_loop_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Event flag indicating the socket is ready for reading. */
#define OV_EVENT_IO_IN 0x01
/** Event flag indicating the socket is ready for writing. */
#define OV_EVENT_IO_OUT 0x02
/** Event flag indicating an error condition on the socket. */
#define OV_EVENT_IO_ERR 0x04
/**
 * Do *not* rely on the CLOSE event - it is not triggered
 * as you might expect!
 * Instead, check for EOF in your io_callbacks.
 *
 * In particular a peer which is done sending (half close) is reported
 * as CLOSE by a loop only if the socket is registered for
 * OV_EVENT_IO_IN, or for neither IN nor OUT: the kqueue loop watches
 * the input of a socket which is registered for OUT without IN not at
 * all, and reports nothing but writability (and errors) for it. Code
 * which stops reading relies on this (a socket whose peer is done
 * sending is readable forever), so it is the contract, not a defect:
 * whoever needs the end of the input registers for IN and reads.
 *
 * The loops report a half close of the peer as CLOSE (epoll: EPOLLRDHUP,
 * kqueue: EV_EOF of the read filter, poll: POLLRDHUP of Linux, POLLHUP of
 * macOS), with IN if the socket is registered for IN, and release the socket
 * once no input is left to read (an output registration of the socket ends
 * with it). A poll of a system which has neither reports it as IN only (a
 * read of 0).
 *
 * CLOSE MAY be reported once only, and with or without IN, and in an
 * event of its own while input is unread still (kqueue: the end of the
 * write side, OUT|CLOSE, in front of the event of the input). A loop MAY
 * release the socket with it (no further call). So a callback which gets
 * CLOSE (or ERR) reads all there is, until EOF or EAGAIN, whatever else the
 * events say: input left unread then MAY never be reported again. With
 * epoll (level triggered) a HUP with unread input calls the callback again
 * and again until it drained the socket or unset it.
 */
#define OV_EVENT_IO_CLOSE 0x08
/** Event flag indicating a socket has opened. */
#define OV_EVENT_IO_OPEN 0x10

/** Sentinel value representing an invalid or unassigned timer ID. */
#define OV_TIMER_INVALID 0
/** Maximum valid timer ID value. */
#define OV_TIMER_MAX UINT_MAX
/** Runtime limit value instructing the event loop to run indefinitely. */
#define OV_RUN_MAX UINT64_MAX
/** Runtime limit value instructing the event loop to execute a single iteration. */
#define OV_RUN_ONCE 0

/** Default maximum number of sockets monitored by an event loop. */
#define OV_EVENT_LOOP_MAX_SOCKETS_DEFAULT 1024
/** Default maximum number of active timers supported by an event loop. */
#define OV_EVENT_LOOP_MAX_TIMERS_DEFAULT 1024

/** Minimum configurable number of sockets for an event loop.
 *
 *  Each implementation accepts a config down to this minimum. One which
 *  needs more for itself (the poll loop: 10 sockets and timers) raises a
 *  smaller config to what it needs, the loop created may so offer more
 *  than was asked for, never less. */
#define OV_EVENT_LOOP_SOCKETS_MIN 1
/** Minimum configurable number of timers for an event loop. */
#define OV_EVENT_LOOP_TIMERS_MIN 1

/** Maximum number of timers of an event loop: a larger config is lowered
 *  to it by ov_event_loop_config_adapt_to_runtime (the poll loop allocates
 *  all of them at once, and indexes its heap of them with 32 bits). */
#define OV_EVENT_LOOP_TIMERS_MAX (1u << 19)

#include <stdbool.h>
#include <stdint.h>

#include "ov_socket.h"
#include <pthread.h>

/** Magic byte identifying an initialized ov_event_loop structure. */
#define OV_EVENT_LOOP_MAGIC_BYTE 0xabba

/** JSON configuration key for the event loop object. */
#define OV_EVENT_LOOP_KEY "eventloop"
/** JSON configuration key for maximum socket capacity. */
#define OV_EVENT_LOOP_KEY_MAX_SOCKETS "sockets"
/** JSON configuration key for maximum timer capacity. */
#define OV_EVENT_LOOP_KEY_MAX_TIMERS "timers"

typedef struct ov_event_loop ov_event_loop;
typedef struct ov_event_loop_config ov_event_loop_config;
/** Opaque forward declaration for an event loop event entry. */
typedef struct ov_event_loop_event ov_event_loop_event;

/*---------------------------------------------------------------------------*/

/**
 * Capacity configuration for an ov_event_loop instance.
 */
struct ov_event_loop_config {

    /** Maximum capacity limits for monitored resources. */
    struct {

        uint32_t sockets; /**< Maximum number of monitored sockets. */
        uint32_t timers;  /**< Maximum number of scheduled timers. */

    } max; /**< Maximum capacity limits for monitored resources. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*---------------------------------------------------------------------------*/

/**
 * Abstract event loop interface supporting socket I/O and one-shot timers.
 */
struct ov_event_loop {

    uint16_t magic_byte; /**< Magic byte identifying an ov_event_loop structure. */
    uint16_t type;       /**< Implementation-specific event loop type identifier. */

    /*------------------------------------------------------------------*/

    /** Don't call that method directly */
    ov_event_loop *(*free)(ov_event_loop *self);
    /** Return true if the event loop is currently running. */
    bool (*is_running)(const ov_event_loop *self);

    /**
     * Stop self from running. If self does not run, the next run returns
     * at once (and the one after it runs again).
     */
    bool (*stop)(ov_event_loop *self);

    /**
     * Run the loop and handle events until
     * (A) the loop is stopped,
     * (B) or max_runtime_usec exceeded.
     *
     * @note   a max_runtime_usec of OV_RUN_ONCE
     *         MUST run the loop exactly ONCE: one iteration, which does
     *         not wait for events. An implementation MAY handle a limited
     *         number of ready sockets with one iteration (the epoll and
     *         kqueue loops take one batch of events from the kernel);
     *         the others are not lost, they are handled by the next run.
     *
     * @note   maximum supported runtime is UINT64_MAX usec
     *
     * @param self             eventloop to run
     * @param max_runtime_usec max loop runtime in microseconds
     */
    bool (*run)(ov_event_loop *self, uint64_t max_runtime_usec);

    /*------------------------------------------------------------------*/

    /** Socket I/O callback registration interface. */
    struct {

        /**
         * Set a callback to a socket_fd
         *
         * @param self     eventloop to use
         * @param socket   socket fd to use
         * @param events   events to listen to (OR of ov_events)
         * @param userdata optional data for callback
         * @param callback mandatory callback for fd
         *
         * BEWARE: the callback *must* check for EOF (`read` /
         * `write` returns 0) and return `false` in that case!
         *
         * The return value of the callback is NOT acted on by each
         * loop (the kqueue loop ignores it): a callback which is done
         * with its socket MUST unset it (or close it via the owner of
         * the registration) itself, returning false is not enough.
         *
         * A socket which is registered is registered anew (events,
         * userdata and callback are replaced). If that fails (the
         * arguments or the kernel refused the change), the epoll and
         * kqueue loops keep the old registration as it was (events,
         * userdata, callback): its old callback is still called. A
         * caller which wants it gone unsets the socket.
         *
         * While the callback of socket is running, set and unset of another
         * thread wait until it returned: the caller MUST NOT hold a lock
         * the callback may wait for.
         *
         * @note           access over socket_fd number
         */
        bool (*set)(ov_event_loop *self, int socket, uint8_t events,
                    void *userdata,
                    bool (*callback)(int socket_fd, uint8_t events,
                                     void *userdata));

        /**
         * Unset a callback of a socket_fd
         *
         * @param self     eventloop to use
         * @param socket   socket fd to use
         * @param userdata optional pointer to get out some
         *                 userdata set during callback.set; NULL if the
         *                 socket was not registered
         *
         * @returns true if no callback of socket is registered (any
         *          more): also for a socket which was not registered,
         *          whatever its number (*userdata is NULL then). False for
         *          an invalid loop or a negative socket; the poll loop
         *          refuses its internal wakeup fds (false, left as they
         *          are).
         *          The epoll loop uses fds of its own for its timers: an
         *          unset of such an fd (a socket closed by the caller,
         *          whose number a timer took) returns true and leaves the
         *          timer as it is, *userdata is NULL. Timers are unset by
         *          timer.unset only.
         */
        bool (*unset)(ov_event_loop *self, int socket, void **userdata);

    } callback; /**< Socket I/O callback registration interface. */

    /*------------------------------------------------------------------*/

    /** One-shot timer registration interface. */
    struct {

        /**
         * Set a timer callback at target_usec. ONE SHOT ONLY
         *
         * The timer is invalid after call. Any data pointer
         * MAY be reused in a next timer->set to create interval
         * style timers.
         *
         * Time accuracy MAY be dependent on the implementation and
         * load.
         *
         * @param self          eventloop to use
         * @param relative_usec relative target callback time in usecs, any:
         *                      one too far to be reached (UINT64_MAX) is a
         *                      timer which practically never fires
         * @param data          optional user data for callback
         * @param callback      mandatory callback at target time
         *
         * @returns        uint32_t id for timer
         *                 OV_TIMER_INVALID on error
         *
         * @note           There is no guarantee whatsoever about
         *                 the way the timer ids are acquired,
         *                 they might start off with 0 and
         *                 increase, but that is in no way
         *                 guaranteed!
         */
        uint32_t (*set)(ov_event_loop *self, uint64_t relative_usec, void *data,
                        bool (*callback)(uint32_t id, void *data));

        /**
         * Unset a timer with timer_id
         *
         * @param self     eventloop to use
         * @param id       timer id to use
         * @param userdata optional output pointer to retrieve the userdata
         *                 handed over with set
         */
        bool (*unset)(ov_event_loop *self, uint32_t id, void **userdata);

    } timer; /**< One-shot timer registration interface. */

    int log_fd; /**< Optional file descriptor used for event loop logging. */

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);
};

/*
 *      ------------------------------------------------------------------------
 *
 *      DEFAULT EVENT LOOP CREATION
 *
 *      ------------------------------------------------------------------------
 */

/**
        Create a default event loop config

                {
                        .sockets = OV_EVENT_LOOP_MAX_SOCKETS_DEFAULT,
                        .timers  = OV_EVENT_LOOP_MAX_TIMERS_DEFAULT
                } max;
*/
ov_event_loop_config ov_event_loop_config_default(void);

/*---------------------------------------------------------------------------*/

/**
        Return a default event loop.
*/
ov_event_loop *ov_event_loop_default(ov_event_loop_config config);

/*---------------------------------------------------------------------------*/

/**
        Call the free function on the eventloop

        Sockets which are still registered (callback.set without
        callback.unset) are closed with the loop. Unset a socket before the
        loop is freed if it is to be kept, or closed by its owner: closed
        again afterwards, its number may belong to some other file.

        MUST NOT be called while the loop runs or other threads use it.
*/
void *ov_event_loop_free(void *eventloop);

/**
        To be called by the free of each implementation of an event loop.

        The loop which set up the signals is the one the signal handler
        stops. A loop freed by its own free (loop->free(loop)) instead of
        ov_event_loop_free stayed that loop: the next signal called stop of
        freed memory.
*/
void ov_event_loop_forget(ov_event_loop *loop);

/*----------------------------------------------------------------------------*/

/** Schedule a one-shot timer on self via self->timer.set. Returns timer ID or OV_TIMER_INVALID. */
uint32_t ov_event_loop_timer_set(ov_event_loop *self, uint64_t relative_usec,
                                 void *data,
                                 bool (*callback)(uint32_t id, void *data));

/** Cancel a scheduled timer on self via self->timer.unset. */
bool ov_event_loop_timer_unset(ov_event_loop *self, uint32_t id,
                               void **userdata);

/*----------------------------------------------------------------------------*/

/** Register a socket I/O callback on self via self->callback.set. */
bool ov_event_loop_set(ov_event_loop *self, int socket, uint8_t events,
                       void *userdata,
                       bool (*callback)(int socket_fd, uint8_t events,
                                        void *userdata));

/** Unregister a socket I/O callback on self via self->callback.unset. */
bool ov_event_loop_unset(ov_event_loop *self, int socket, void **userdata);

/*----------------------------------------------------------------------------*/

/** Run the event loop for up to max_runtime_usec microseconds via self->run. */
bool ov_event_loop_run(ov_event_loop *self, uint64_t max_runtime_usec);

/** Stop an event loop via self->stop: the run in progress, or the next one. */
bool ov_event_loop_stop(ov_event_loop *self);

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      COMMON EVENT LOOP FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
        Check if the magic_byte is set and cast on success to
        ov_event_loop.
*/
ov_event_loop *ov_event_loop_cast(const void *);

/**
 * Setup signals in event loop:
 * Disable signals like SIGPIPE which should be ignored anyways because
 * they bear no benefit.
 * Register appropriate handlers for signals like SIGINT.
 *
 * To be called by the application (main), the constructors of the loops
 * do not call it: the handlers are process wide and stop this loop.
 */
bool ov_event_loop_setup_signals(ov_event_loop *loop);

/*---------------------------------------------------------------------------*/

/**
        Set the magic_byte,
        and the custom type field.
*/
bool ov_event_loop_set_type(ov_event_loop *self, uint16_t type);

/*---------------------------------------------------------------------------*/

/**
        Adapt the eventloop config to the runtime environment: 0 is the
        minimum, sockets and timers at most RLIMIT_NOFILE, timers at most
        OV_EVENT_LOOP_TIMERS_MAX. On macOS sockets at most OPEN_MAX - 2: the
        poll loop polls its 2 wakeup sockets too, poll() fails beyond
        OPEN_MAX fds.
*/
ov_event_loop_config
ov_event_loop_config_adapt_to_runtime(ov_event_loop_config config);

/*---------------------------------------------------------------------------*/

/**
        Default connection accept implementation for STREAM based sockets.

        This function will accept all incomming connections and set the
        event callbacks at the accepted connection sockets.

        @note This function uses the IO callback interface of the actual
        (ANY) ov_event_loop implementation and add the IO callback to all
        accepted connection fds.

        @note To cleanup data @see ov_event_remove_default_connection_accept
        MUST be used at the socket.

        @note This function MAY be used to add some auto accept like behaviour
        to STREAM based sockets.

        @note The added connection callback SHOULD unset the callback
        at the socket on connection close.

        @param loop     eventloop to use
        @param socket   listening socket_fd
        @param events   events to listen at connection socket
        @param data     data to be passed to callback
        @param callback connection callback to be called on IO events
        @returns true if the accept callback was set at the listener socket.
*/
bool ov_event_add_default_connection_accept(
    ov_event_loop *loop, int socket, uint8_t events, void *data,
    bool (*callback)(int connection_socket, uint8_t connection_events,
                     void *data));

/*---------------------------------------------------------------------------*/

/**
        Remove all default connection accept data from a socket.
        Counterpart to @see ov_event_add_default_connection_accept.
*/
bool ov_event_remove_default_connection_accept(ov_event_loop *self, int socket);

/*---------------------------------------------------------------------------*/

/**
        Create an event loop config, based on a JSON config.

        Valid input:

        {
                "OV_EVENT_LOOP_KEY" :
                {
                        "OV_EVENT_LOOP_KEY_MAX_SOCKETS" : 1,
                        "OV_EVENT_LOOP_KEY_MAX_TIMERS" : 1,
                }
        }

        OR without the additional keyed object

        {
                "OV_EVENT_LOOP_KEY_MAX_SOCKETS" : 1,
                "OV_EVENT_LOOP_KEY_MAX_TIMERS" : 1,
        }

        @note this double input is done to support automated
        load out of some bigger config e.g.

        {
                "OV_EVENT_LOOP_KEY" : { ... },
                "OV_APP_KEY" : { ... },
                "OV_SSL_KEY" : { ... }
        }

        @param value    some config
        @returns parsed items set to config or empty config.
*/
ov_event_loop_config ov_event_loop_config_from_value(const ov_value *value);

/*---------------------------------------------------------------------------*/

/**
        Create some JSON value based on an event loop config

        @param config   Config to create

        @returns
        {
                "OV_EVENT_LOOP_KEY_MAX_SOCKETS" : 1,
                "OV_EVENT_LOOP_KEY_MAX_TIMERS" : 1,
        }

        The return value was choosen to add the output to some
        bigger config using OV_EVENT_LOOP_KEY
*/
ov_value *ov_event_loop_config_to_value(ov_event_loop_config config);

/*---------------------------------------------------------------------------*/

/**
        Ensure the process-wide reserve file descriptor is open so
        ov_event_loop_drain_emfile_accept() can drain a pending connection
        if accept() fails with EMFILE or ENFILE.
*/
void ov_event_loop_reserve_spare_fd(void);

/*---------------------------------------------------------------------------*/

/**
        Drain one pending connection from a listening socket after accept()
        failed with EMFILE or ENFILE, using the reserved spare file descriptor,
        so level-triggered event loops do not busy-spin at 100% CPU.

        @param socket_fd  listening socket file descriptor
*/
void ov_event_loop_drain_emfile_accept(int socket_fd);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_event_loop_h */
