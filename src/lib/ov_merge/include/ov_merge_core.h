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
        @file           ov_merge_core.h
        @author         Markus Töpfer
        @date           2026-12-22

        Forwards the RTP of two multicast groups to each other.

        A merge has two groups, of IPv4: IPv6 is not supported. Whatever arrives at one of them is sent to the
        other one, octet by octet as it is: SSRC, sequence number and timestamp
        are the ones of the talker, so mixers go on to know a talker by its
        SSRC (nobody hears himself, who talks in both loops is mixed once).

        What is NOT forwarded:

         -  Whatever this core sent itself: its datagrams arrive at the other
            group, and would go back and forth without end. They are known by
            their source address and port.
         -  A talker (SSRC) from another source than its first one, as mixers
            do it, until the talker was silent for 5 seconds. With this, two
            instances which forward the same groups do not send the copies of
            each other in circles either.
         -  What was forwarded already: the same sequence number of a talker,
            within the last 64 ones. Numbers which are further off are the
            ones of a talker who started again, once within a second at most.
            What continues the numbers from before is forwarded as well.
            Whatever else goes wrong, datagrams go in circles no more than
            twice, however many they are.
         -  A talker who sends to both groups anyway.
         -  Anything but RTP, and RTCP.

        A group is part of one running merge only. Another merge with it is
        not active until the group is free: else the audio of a loop reached
        loops nobody merged it with.

        A merge is active as long as its sockets are open. If they cannot be
        opened, or fail, they are tried again every 5 seconds.

        Not thread safe: to be used by the thread of the event loop only.

        ------------------------------------------------------------------------
*/
#ifndef ov_merge_core_h
#define ov_merge_core_h

#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Talkers (SSRCs) of one merge at once, further ones are not forwarded until
 * one of them was silent for 5 seconds. */
#define OV_MERGE_CORE_MAX_TALKERS 64

/** Merges of one core, each one has 4 sockets. */
#define OV_MERGE_CORE_MAX_MERGES 200

/** Opaque instance. */
typedef struct ov_merge_core ov_merge_core;

/** Configuration of ov_merge_core_create. */
typedef struct ov_merge_core_config {

    /** Event loop, left to the caller (required). */
    ov_event_loop *loop;

    struct {

        void *userdata; /**< Passed to the callback. */

        /** A merge became active, or is not any more. Not called for a merge
         * which is removed. The callback must not change the merges, nor
         * free the core. */
        void (*state)(void *userdata, const char *id, bool active);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } callbacks; /**< Callback, optional. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_merge_core_config;

/** Counters of a merge, see ov_merge_core_get_stats. */
typedef struct ov_merge_core_stats {

    uint64_t forwarded; /**< Datagrams sent to the other group. */
    uint64_t own;       /**< Ignored: sent by this core. */
    uint64_t foreign;   /**< Ignored: SSRC of another source. */
    uint64_t both;      /**< Ignored: the talker sends to both groups. */
    uint64_t invalid;   /**< Ignored: no RTP. */
    uint64_t refused;   /**< Ignored: too many talkers. */
    uint64_t repeated;  /**< Ignored: forwarded already. */

    /** For counters of later versions, set to 0. */
    uint64_t reserved[8];

} ov_merge_core_stats;

/** @returns NULL without event loop, or on error */
ov_merge_core *ov_merge_core_create(ov_merge_core_config config);

/** End all merges and free the core.
 * @returns NULL on success, self if self is no core */
ov_merge_core *ov_merge_core_free(ov_merge_core *self);

/** data as ov_merge_core, NULL if it is none. */
ov_merge_core *ov_merge_core_cast(const void *data);

/**
    Replace the set of merges:

        ov_merge_core_update_begin(core);
        ov_merge_core_add(core, ...);     // each merge of the new set
        ov_merge_core_update_end(core);

    end removes each merge which was not added since begin, and starts the new
    ones. Merges within both sets go on without interruption.
*/
bool ov_merge_core_update_begin(ov_merge_core *self);

/** Add a merge of the groups a and b, see ov_merge_core_update_begin.
 * @returns false if this is no merge: no id, no multicast address of IPv4, the
 * same group twice, or too many merges */
bool ov_merge_core_add(ov_merge_core *self, const char *id,
                       ov_socket_configuration a, ov_socket_configuration b);

/** End of an update, see ov_merge_core_update_begin. */
bool ov_merge_core_update_end(ov_merge_core *self);

/** Call the callback with the state of each merge. */
void ov_merge_core_report(ov_merge_core *self);

/** Number of merges, active or not. */
size_t ov_merge_core_count(const ov_merge_core *self);

/** True if the merge is there and active. */
bool ov_merge_core_is_active(const ov_merge_core *self, const char *id);

/** Counters of a merge since it was added.
 * @returns false if there is no such merge */
bool ov_merge_core_get_stats(const ov_merge_core *self, const char *id,
                             ov_merge_core_stats *stats);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_merge_core_h */
