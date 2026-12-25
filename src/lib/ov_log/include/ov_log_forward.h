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
        @file           ov_log_forward.h
        @author         Markus Töpfer

        @date           2026-12-13

        @brief          Queue of all log messages of the process, for somebody
                        who sends them to another place.

        ov_log knows no network. Once started, each message logged is put into
        a queue in addition to its output, whatever the level of the output
        is: also the ones which are not written locally, and the ones logged
        while the log is muted. (See ov_log_forward_set_level to limit them.) Who forwards them (ov_core_client to ov_cc)
        takes them from there, so nobody who logs ever waits for the network.

        The queue is limited. Without somebody who takes the messages the
        oldest ones are dropped, and the next ones taken begin with a message
        which tells how many were lost.

        ------------------------------------------------------------------------
*/
#ifndef ov_log_forward_h
#define ov_log_forward_h

#include "ov_log.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Most messages kept. */
#define OV_LOG_FORWARD_MAX_ENTRIES 10000

/** Most memory used by the messages kept, in bytes. */
#define OV_LOG_FORWARD_MAX_BYTES (16 * 1024 * 1024)

/** Share of both limits for the messages of others, see ov_log_forward_add. */
#define OV_LOG_FORWARD_OTHERS_SHARE 4

/** One log message. All strings are valid UTF-8 and never NULL. */
typedef struct ov_log_entry {

    struct ov_log_entry *next; /**< The next one logged, NULL: the last. */

    char uuid[37]; /**< Unique for each message (random, version 4). */
    char time[32]; /**< UTC, e.g. "2026-12-13T10:11:12.123456Z". */

    int64_t pid;             /**< Process which logged the message. */
    const char *application; /**< Name given to ov_log_forward_start. */
    const char *host;        /**< Name of the host of the process. */

    ov_log_level level;   /**< Severity. */
    const char *file;     /**< Source file. */
    const char *function; /**< Function within file. */
    size_t line;          /**< Line within file. */
    const char *message;  /**< Text of the message. */

    /** Empty for a message of this process. Else who it was received from, as
     * host and pid are only what the sender claims, see ov_log_forward_add. */
    const char *origin;

    size_t bytes; /**< Memory used by the entry. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[4];

} ov_log_entry;
/* The layout is frozen within version 4; reserved[] is for later versions
 * (callers pass stack-allocated ov_log_entry instances to ov_log_forward_add). */

/**
 * Start to queue each message logged. To be called first in main(): what was
 * logged before is not queued.
 *
 * @param application  name of the application, or argv[0]: whatever is in
 *                     front of the last '/' is ignored
 * @return             true if started, also if it was started before (the
 *                     application is the new one then)
 */
bool ov_log_forward_start(char const *application);

/**
 * Queue the messages of this process up to a level only, e.g. OV_LOG_INFO to
 * leave out the ones for developers. Default: all. The ones of others
 * (ov_log_forward_add) are queued in any case. May be called at any time.
 *
 * @return false if level is none
 */
bool ov_log_forward_set_level(ov_log_level level);

/**
 * Queue a message of another process, e.g. of a client, with its own host, pid,
 * uuid and time. It is not written to the outputs of ov_log.
 *
 * @param entry  copied without next and bytes. uuid, time and origin (who it
 *               was received from, not empty) are required, other strings
 *               which are NULL are empty ones
 * @return       false if it is not started, a required field is missing, there
 *               is no memory, or if the
 *               messages of others have their share of the queue already: they
 *               must not push the ones of this process out
 */
bool ov_log_forward_add(ov_log_entry const *entry);

/** Stop to queue messages, and drop the ones which were not taken. */
void ov_log_forward_stop(void);

/** True between ov_log_forward_start() and ov_log_forward_stop(). */
bool ov_log_forward_is_started(void);

/**
 * Take the oldest messages out of the queue.
 *
 * @param max_entries  most messages to take. One more is returned, if messages
 *                     were lost: the one which tells so, at the beginning
 * @param max_bytes    most memory of them. The first one is taken in any case
 * @return             list of messages to be freed with ov_log_entry_free,
 *                     NULL if there is none
 */
ov_log_entry *ov_log_forward_take(size_t max_entries, size_t max_bytes);

/** Number of messages in the queue. */
size_t ov_log_forward_waiting(void);

/** Free a list of messages. @return NULL */
ov_log_entry *ov_log_entry_free(ov_log_entry *list);

/**
 * While paused, the messages of the calling thread are not queued (but written
 * as usual). For the one who forwards them: if sending logs something, there
 * was something to send again, forever.
 */
void ov_log_forward_pause(bool pause);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_log_forward_h */
