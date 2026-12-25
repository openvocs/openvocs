/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_core.h
        @author         Markus Töpfer

        @date           2025-01-10


        ------------------------------------------------------------------------
*/
#ifndef ov_vad_core_h
#define ov_vad_core_h

#include <ov_base/ov_constants.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_value/ov_vad_config.h>
#include <ov_codec/ov_codec_factory.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * Talkers (SSRCs) listened to in one loop at once. Beyond, the silent talker
 * heard least recently is replaced; if all are on, the sender address
 * holding most talkers gives up its talker heard least recently, if it holds
 * more than the new sender would; else the new SSRC is not listened to.
 */
#define OV_VAD_CORE_MAX_TALKERS_PER_LOOP 32

#ifndef OV_KEY_TALKERS_PER_SENDER
/** Key of limits.talkers_per_sender in a VAD configuration. */
#define OV_KEY_TALKERS_PER_SENDER "talkers_per_sender"
#endif

/** Opaque multicast RTP voice-activity-detection engine. */
typedef struct ov_vad_core ov_vad_core;

/** Configuration for ov_vad_core_create(). */
typedef struct ov_vad_core_config {

    ov_event_loop *loop; /**< Event loop driving multicast IO and timers (required). */

    /**
     * VAD signal thresholds; any 0 field is replaced by its default
     * (OV_DEFAULT_ZERO_CROSSINGS_RATE_THRESHOLD_HZ,
     * OV_DEFAULT_POWERLEVEL_DENSITY_THRESHOLD_DB). Must be finite.
     */
    ov_vad_config vad;

    /** Activation/deactivation hysteresis frame thresholds. */
    struct {

        /** Consecutive voice frames required to activate a talker (default 3). */
        uint32_t frames_activate;

        /** Consecutive non-voice frames required to deactivate a talker (default 25). */
        uint32_t frames_deactivate;

        /**
         * Talkers (SSRCs) of one sender address in a loop at most, 0 for
         * all of them (OV_VAD_CORE_MAX_TALKERS_PER_LOOP). With a share, a
         * sender at it replaces its own silent talkers only, and a flood of
         * SSRCs of one sender does not lock out the others. The ice proxy
         * sends for all its clients from one address: a share below the
         * talkers it carries leaves some of them unheard.
         */
        uint32_t talkers_per_sender;

    } limits; /**< Frame-count hysteresis limits. */

    /** State-change notification callback table. */
    struct {

        void *userdata; /**< Opaque userdata pointer passed to callbacks.vad. */

        /**
         * Called whenever a loop's aggregate voice state changes (on as long
         * as at least one talker is active). Required.
         */
        void (*vad)(void *userdata, const char *loop, bool on);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } callbacks; /**< State-change callbacks. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vad_core_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Voice activity detection on multicast loops.
 *
 * Listens to the RTP streams of the loops added. All streams are expected
 * to be opus. A talker (SSRC) is on after `frames_activate` frames with
 * voice and off after `frames_deactivate` frames without, or if its frames
 * stop coming for 200ms. Loops whose frames stopped are checked every 500ms
 * - hence such a loop is reported off up to 700ms after its last frame.
 *
 * A loop whose socket fails stays: It is reported off and its socket is
 * opened anew - at once if it had been open for 5s at least, else (and if
 * opening it fails) by the idle check every 5s until it works.
 *
 * Not thread safe: To be used from the thread of the event loop only.
 *
 * callbacks.vad must not change the loops: ov_vad_core_add_loop,
 * ov_vad_core_remove_loop and ov_vad_core_update_loops_begin / _end fail
 * when called from within it. It must not free the core either:
 * ov_vad_core_free refuses it there and returns the core.
 */
ov_vad_core *ov_vad_core_create(ov_vad_core_config config);
/**
 * Stop all timers/sockets and free an ov_vad_core instance (NULL is safe).
 *
 * @return NULL, or self if it was not freed: called from within
 * callbacks.vad.
 */
ov_vad_core *ov_vad_core_free(ov_vad_core *self);
/** Cast an untyped pointer to ov_vad_core if magic bytes match. */
ov_vad_core *ov_vad_core_cast(const void *data);

/**
 * Reads
 *
 * {
 *   "limits" : { "activate" : 3, "deactivate" : 25,
 *                "talkers_per_sender" : 0 },
 *   "vad" : { "zero_crossings_rate_hertz" : 10000,
 *             "powerlevel_density_dbfs" : -50 }
 * }
 *
 * Whatever is missing or invalid is left 0, i.e. becomes the default.
 */
ov_vad_core_config ov_vad_core_config_from_value(const ov_value *in);

/**
 * Listen to a loop. If the loop is known already, nothing happens - unless
 * its socket changed: Then the loop is removed and added anew.
 *
 * @return true if the loop is known to the VAD now. That does NOT mean that
 * the VAD receives its audio already: if the socket could not be opened
 * (e.g. the network is not up yet), the loop is kept nevertheless, an error
 * is logged, and the socket is tried again every 5 seconds. Until then
 * the loop is never reported as on. false if the loop was not added: invalid
 * arguments, no host in `socket`, or out of memory.
 *
 * At most 32 new talkers (SSRCs) are taken per loop and second, at most 8
 * of them from the same sender address.
 */
bool ov_vad_core_add_loop(ov_vad_core *self, const char *loop,
                          ov_socket_configuration socket);

/**
 * @return true if the VAD listens to the loop (it was added), false
 * otherwise or for invalid arguments.
 */
bool ov_vad_core_has_loop(const ov_vad_core *self, const char *loop);

/**
 * Stop listening to a loop. If the loop is on, it is reported off before.
 */
bool ov_vad_core_remove_loop(ov_vad_core *self, const char *loop);

/**
 * Replace the set of loops by another one:
 *
 * ov_vad_core_update_loops_begin(vad);
 * ov_vad_core_add_loop(vad, ...); // for each loop of the new set
 * ov_vad_core_update_loops_end(vad);
 *
 * `ov_vad_core_update_loops_end` removes all loops which were not added
 * since `ov_vad_core_update_loops_begin`. Loops contained in both sets
 * are not touched and keep their state.
 *
 * At most 1024 loops are listened to, at any time: A new one beyond replaces
 * one which was not added since `ov_vad_core_update_loops_begin`. So add the
 * loops the VAD has already (`ov_vad_core_has_loop`) before the new ones.
 */
bool ov_vad_core_update_loops_begin(ov_vad_core *self);
/** Finish a loop-set update, removing any loop not re-added since begin. */
bool ov_vad_core_update_loops_end(ov_vad_core *self);

/**
 * Calls the callback for each loop which is on - for someone who lost track,
 * e.g. because its connection to us broke.
 */
bool ov_vad_core_report_active_loops(ov_vad_core *self);

/**
 * @return number of loops we listen to
 */
size_t ov_vad_core_count_loops(const ov_vad_core *self);

/**
 * Set the thresholds. Whatever is 0 is set to its default. Values which are
 * no finite numbers are refused.
 */
bool ov_vad_core_set_vad(ov_vad_core *self, ov_vad_config config);

/**
 * @return the thresholds in use
 */
ov_vad_config ov_vad_core_get_vad(const ov_vad_core *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vad_core_h */
