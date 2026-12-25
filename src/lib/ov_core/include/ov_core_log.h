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
        @file           ov_core_log.h
        @author         Markus Töpfer

        @date           2026-12-13

        @brief          Log messages of all daemons and of the control itself.

        Each process has a store of ov_worm (append only, encrypted, each record
        chained to the one before) of its own:

            <path>/<host>/<pid>/audit_YYYY-MM-DD.log

        host and pid are the ones of the messages. Characters of the host other
        than letters, digits, '.', '-' and '_' are replaced by '_'. A pid may be
        used again by another process: its messages are added to the same store,
        each one has the name of the application.

        Messages with an origin were passed on for a client, host and pid are
        what it claims. They have stores of their own:

            <path>/<host>/<pid>.client/audit_YYYY-MM-DD.log

        A package of a daemon is written to the stores of 16 processes at
        most, and a daemon writes to the stores of 64 processes within 5
        minutes at most: else whatever a daemon claims made as many stores,
        each with its own files and sync. The messages of further processes
        go, with their own host and pid, to the overflow store of the
        daemon (a store of the clients, named by the name of the daemon):

            <path>/<name of the daemon>/0.client/audit_YYYY-MM-DD.log

        A store which is damaged is renamed, and a new one begun:

            <path>/<host>/<pid>.damaged-<time>

        A record is one package of messages:

            {
                "daemon"   : { "type" : "vocs", "name" : "..." },
                "messages" : [ see ov_log_value.h ]
            }

        "daemon" is what the daemon is registered as, the messages of the
        control are without.

        Files which were not written to for some days are removed, with the
        directories left empty. If the clock went on by over a day more than this host was
        running (it was off for days, or the clock is wrong), they are kept that
        much longer: a clock which is ahead does not remove all messages. Once
        the host was running for twice the days with this clock it is taken for
        right, and nothing is kept longer any more. The time known is in the
        file .clock within path.

        The tool ov_cc_log shows the messages of a file.

        ------------------------------------------------------------------------
*/
#ifndef ov_core_log_h
#define ov_core_log_h

#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Days the messages are kept. */
#define OV_CORE_LOG_DEFAULT_DAYS 10
/** Max size of all files. */
#define OV_CORE_LOG_DEFAULT_BYTES (10ULL * 1024 * 1024 * 1024)

/** Opaque log instance. */
typedef struct ov_core_log ov_core_log;

/** Configuration of ov_core_log_create. */
typedef struct ov_core_log_config {

    /** Directory of the stores (required), created if needed. */
    char path[PATH_MAX];

    /** File with the key of the stores (required). Created with a random key
     * if there is none. Without this key the stores cannot be read. */
    char key[PATH_MAX];

    /** Days to keep the messages, 0: default. */
    uint32_t days;

    /** Size of all files, 0: default. If they are larger, the ones which were
     * not written to for the longest time are removed, even if they are not
     * old. The ones of the clients have a quarter of it. Each file counts with
     * 64 kB in addition. Checked each few minutes. */
    uint64_t max_bytes;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_core_log_config;

/**
    Create the log, and a thread which writes the messages of this process (see
    ov_log_forward_start) each second and removes old ones each hour.

    Directory and key are created with the first messages.
*/
ov_core_log *ov_core_log_create(ov_core_log_config config);

/** Write the last messages of this process, and free the log: NULL on success,
 * self if self is no ov_core_log. */
ov_core_log *ov_core_log_free(ov_core_log *self);

/** data as ov_core_log, NULL if it is none. */
ov_core_log *ov_core_log_cast(const void *data);

/**
    Write a package of messages of a daemon, by any thread. They are on disk
    afterwards. Whatever is no log message is left out (and logged).

    @param self     the log
    @param daemon   object with type and name of the daemon
    @param messages array of messages
    @returns false if messages is no array, or if they could not be written: to
    be sent once more
*/
bool ov_core_log_write(ov_core_log *self, const ov_value *daemon,
                          const ov_value *messages);

/**
    ov_core_log_write() for a package which may be sent more than once, with the
    same uuid: after a failure the messages which are on disk already are not
    written again, nor is a package all of which was written (its answer was
    lost). Known of the last 128 packages, until the log is freed.

    @param self     the log
    @param daemon   object with type and name of the daemon
    @param uuid     of the package, up to 63 characters. NULL, or a longer one:
                    as ov_core_log_write()
    @param messages array of messages
    @param again    set to true if all of it was written before, may be NULL
*/
bool ov_core_log_write_package(ov_core_log *self, const ov_value *daemon,
                               const char *uuid, const ov_value *messages,
                               bool *again);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_core_log_h */
