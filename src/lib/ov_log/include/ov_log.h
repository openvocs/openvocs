/***
        ------------------------------------------------------------------------

        Copyright 2021 German Aerospace Center DLR e.V. (GSOC)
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

        This file is part of the openvocs project. http://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_log.h
        @author         Michael Beer

        @brief          Thread-safe, fork-safe, log-injection-hardened logging
                        facility supporting per-module and per-function levels,
                        plain text and JSON formats, log rotation, and systemd
                        journal output.

        ------------------------------------------------------------------------
*/
#ifndef ov_log_ng_h
#define ov_log_ng_h

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Log severity levels aligned with syslog priorities (0 = highest severity).
 */
typedef enum {

    OV_LOG_EMERG = 0, /**< System is unusable */
    OV_LOG_ALERT = 1, /**< Action must be taken immediately */
    OV_LOG_CRIT,      /**< Critical conditions */
    OV_LOG_ERR,       /**< Error conditions */
    OV_LOG_WARNING,   /**< Warning conditions */
    OV_LOG_NOTICE,    /**< Normal but significant condition */
    OV_LOG_INFO,      /**< Informational messages */
    OV_LOG_DEBUG,     /**< Debug-level messages */
    OV_LOG_DEV,       /**< Verbose developer-only trace messages */
    OV_LOG_INVALID,   /**< Sentinel for invalid/unknown log level */

} ov_log_level;

/**
 * Parse a lowercase severity name (e.g. "info", "error") into an ov_log_level.
 *
 * @param level  NUL-terminated severity name
 * @return       matching ov_log_level, or OV_LOG_INVALID if unknown or NULL
 */
ov_log_level ov_log_level_from_string(char const *level);

/**
 * Convert an ov_log_level value to its canonical lowercase string name.
 *
 * @param level  log severity level
 * @return       static string name, or NULL if level is out of range
 */
char const *ov_log_level_to_string(ov_log_level level);

/*----------------------------------------------------------------------------*/

/**
 * Initialize the logging subsystem.
 *
 * If not called explicitly, logging still works with default stdout output
 * and lazy table initialization. All functions of ov_log are thread-safe and
 * fork-safe. None of them is async-signal-safe: they take a mutex, and
 * set_output and rotation allocate memory. Do not log from a signal handler.
 * A thread is not cancelled (pthread_cancel) within them, but at its next
 * cancellation point behind.
 *
 * @return true on success, false on allocation failure
 */
bool ov_log_init(void);

/**
 * Drop all custom outputs and reset the global default back to stdout.
 *
 * Every file descriptor still used by a scope is closed, but stdin (0),
 * stdout (1) and stderr (2): those opened by a log rotation and those lent
 * by ov_log_set_output() and not yet handed back - this call ends the loan
 * (see ov_log_set_output). Descriptors handed back by an earlier
 * ov_log_set_output() belong to the caller and are not touched.
 *
 * @return true on success
 */
bool ov_log_close(void);

/*----------------------------------------------------------------------------*/

/**
 * Wire format for emitted log entries.
 */
typedef enum {

    OV_LOG_FORMAT_INVALID = -1, /**< Invalid/unrecognized format */
    OV_LOG_TEXT = 0,            /**< Human-readable plain text (default) */
    OV_LOG_JSON,                /**< Structured RFC 8259 JSON object */

} ov_log_format;

/**
 * Output destination and rotation configuration for a log scope.
 */
typedef struct {

    /** Flags enabling auxiliary logging backends. */
    struct {
        bool systemd : 1; /**< Also forward messages to systemd journal */
    } use;                /**< Backend enable flags */

    /** Optional destination file descriptor (> 0 to write; <= 0 to disable). */
    int filehandle;

    /** Output serialization format (OV_LOG_TEXT or OV_LOG_JSON). */
    ov_log_format format;

    /**
     * File rotation settings.
     *
     * The log file is rotated after messages_per_file messages when path is
     * non-empty and messages_per_file is non-zero. The messages which are in
     * the file already when the output is set count as well (lines of a file
     * larger than 64 MiB are estimated by its first ones). max_num_files is clamped
     * to [1, OV_LOG_ROTATE_MAX_FILES] (including the active log file).
     * path is duplicated internally.
     */
    struct {

        bool use;                 /**< Set internally when rotation is active */
        size_t messages_per_file; /**< Messages written before rotating */
        size_t max_num_files;     /**< Maximum files kept (including active) */
        char *path;               /**< Filesystem path of the active log file */

    } log_rotation; /**< Log file rotation configuration */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_log_output;

/*----------------------------------------------------------------------------*/

/**
 * Convenience macro constructing an ov_log_output compound literal for
 * ov_log_set_output().
 */
#define ov_log_configure(module, function, level, ...)                         \
    ov_log_set_output(module, function, level, (ov_log_output){__VA_ARGS__})

/**
 * Set a custom log output and severity threshold for the global default,
 * a source file (module), or a specific file/function pair.
 *
 * @param module_name    basename of the source file (e.g. "ov_io.c"), or NULL
 *                       for the global default
 * @param function_name  function name within module_name, or NULL for the
 *                       whole module
 * @param level          maximum severity level logged by this scope
 * @param output         destination file descriptor, format, and rotation
 * Ownership of output.filehandle: the caller lends it to the log. It gets it
 * back, to close it, as the return value of the call which takes it from the
 * last scope using it. Two things end that loan for good, the log closes the
 * descriptor itself then: a log rotation and ov_log_close().
 *
 * A rotation replaces the descriptor with a file the log opens, for the
 * rotating scope and for every scope which uses the same descriptor and
 * either has no rotation of its own or rotates the same file. A scope which
 * uses the same descriptor but rotates another path keeps it: the loan goes
 * on for as long as such a scope uses the descriptor. Its messages go on
 * into that descriptor, which is the file renamed by the rotation (path.001,
 * then path.002, ...; once that generation is deleted as the oldest one,
 * a file without name, the messages are lost): nothing warns about that.
 * Do not share a descriptor between scopes rotating different paths; give
 * each scope its own.
 *
 * Messages are written outside the lock of the log, to a copy of the
 * descriptor (stdin, stdout and stderr: the descriptor itself): an output
 * which blocks stops only the threads logging to it, whichever these are (the
 * one of an event loop as well). The journal, and a socket (stdout of a service
 * of systemd), are waited for 100 ms at most for a message, then not for 10 s:
 * what they do not take is dropped. The number of messages the journal did not
 * take is logged once it does again, the one of a socket is not. If the journal is on as well, plain text is not written
 * to a stdout or stderr which is the journal. A message which is
 * being written when this call (or a rotation, or ov_log_close) replaces
 * the descriptor still ends in the file of the previous one, also after the
 * caller closed the descriptor handed back.
 *
 * @return               previous file descriptor to be closed by the caller
 *                       (unless stdout/stderr), or -1.
 *                       -1 with errno 0 is no error and there is nothing to
 *                       close: another scope still uses the previous
 *                       descriptor, or it was opened by a log rotation, or
 *                       it is the one set again.
 *                       -1 with errno != 0 (ENOMEM) is an error, the output
 *                       was not set (also if the rotation path could not be
 *                       copied).
 *                       errno is always set by this call: 0 unless it failed.
 */
int ov_log_set_output(char const *module_name, char const *function_name,
                      ov_log_level level, const ov_log_output output);

/**
 * Set a custom log output as ov_log_set_output does, and hand
 * output.filehandle over to the log, which closes it.
 *
 * Scopes set to the same file by this function share one descriptor and its
 * rotation, whatever descriptors and paths they were set with: if another scope
 * writes to the file already, its descriptor is used and the one given is
 * closed. (The ownership of a descriptor lent by ov_log_set_output does not
 * change: it is handed back by the call which takes it from its last scope.)
 *
 * Each scope counts its own messages, the first one which reaches its
 * messages_per_file rotates the file for all of them. The files kept are the
 * highest max_num_files of the scopes which rotate the file.
 *
 * Standard streams (0, 1, 2) are never closed.
 *
 * @return               as ov_log_set_output: a descriptor lent by the caller
 *                       before, to be closed by the caller, or -1. With errno
 *                       != 0 the output was not set, and output.filehandle
 *                       still belongs to the caller.
 */
int ov_log_set_output_file(char const *module_name, char const *function_name,
                           ov_log_level level, const ov_log_output output);

/*----------------------------------------------------------------------------*/

/**
 * Log a formatted message using an existing va_list.
 *
 * Preserves the caller's errno across the call. Safe for untrusted inputs:
 * JSON strings are RFC 8259 escaped with invalid UTF-8 replaced by U+FFFD;
 * plain-text entries indent continuation lines with a tab and escape C0, DEL,
 * and C1 control sequences so peer data cannot forge entries or inject
 * terminal escape sequences. Messages longer than 10000 bytes are truncated
 * on a valid UTF-8 boundary and marked. Trailing CR/LF are stripped.
 *
 * @param level     severity level
 * @param file      source file path or name (mandatory)
 * @param function  calling function name (defaults to "UNKNOWN" if NULL)
 * @param line      source line number
 * @param format    printf-style format string (mandatory)
 * @param ap        variadic argument list matching format
 * @return          false if arguments are invalid or an enabled write failed
 */
bool ov_log_vng(ov_log_level level, char const *file, char const *function,
                size_t line, char const *format, va_list ap)
    __attribute__((format(printf, 5, 0)));

/**
 * Log a formatted message. Prefer the ov_log_* convenience macros below.
 *
 * Preserves the caller's errno across the call.
 *
 * @param level     severity level
 * @param file      source file path or name (mandatory)
 * @param function  calling function name (defaults to "UNKNOWN" if NULL)
 * @param line      source line number
 * @param format    printf-style format string (mandatory)
 * @return          false if arguments are invalid or an enabled write failed
 */
bool ov_log_ng(ov_log_level level, char const *file, char const *function,
               size_t line, char const *format, ...)
    __attribute__((format(printf, 5, 6)));

/*----------------------------------------------------------------------------*/

/**
 * Suppress all log messages less severe than OV_LOG_ERR (thread-safe).
 */
void ov_log_mute(void);

/**
 * Re-enable full logging after ov_log_mute() (thread-safe).
 * Has no effect if logging is not currently muted.
 */
void ov_log_unmute(void);

/**
 * Query whether non-error log messages are currently muted.
 *
 * @return true if muted, false otherwise
 */
bool ov_log_is_muted(void);

/*----------------------------------------------------------------------------*/

#undef ov_log_dev
#undef ov_log_debug
#undef ov_log_info
#undef ov_log_notice
#undef ov_log_warning
#undef ov_log_error
#undef ov_log_critical
#undef ov_log_alert
#undef ov_log_emergency

/** Log a developer-trace message (OV_LOG_DEV). */
#define ov_log_dev(M, ...)                                                     \
    ov_log_ng(OV_LOG_DEV, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log a debug message (OV_LOG_DEBUG). */
#define ov_log_debug(M, ...)                                                   \
    ov_log_ng(OV_LOG_DEBUG, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log an informational message (OV_LOG_INFO). */
#define ov_log_info(M, ...)                                                    \
    ov_log_ng(OV_LOG_INFO, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log a notice message (OV_LOG_NOTICE). */
#define ov_log_notice(M, ...)                                                  \
    ov_log_ng(OV_LOG_NOTICE, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log a warning message (OV_LOG_WARNING). */
#define ov_log_warning(M, ...)                                                 \
    ov_log_ng(OV_LOG_WARNING, __FILE__, __FUNCTION__, __LINE__, M,             \
              ##__VA_ARGS__)

/** Log an error message (OV_LOG_ERR). */
#define ov_log_error(M, ...)                                                   \
    ov_log_ng(OV_LOG_ERR, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log a critical condition message (OV_LOG_CRIT). */
#define ov_log_critical(M, ...)                                                \
    ov_log_ng(OV_LOG_CRIT, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log an alert message (OV_LOG_ALERT). */
#define ov_log_alert(M, ...)                                                   \
    ov_log_ng(OV_LOG_ALERT, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)

/** Log an emergency message (OV_LOG_EMERG). */
#define ov_log_emergency(M, ...)                                               \
    ov_log_ng(OV_LOG_EMERG, __FILE__, __FUNCTION__, __LINE__, M, ##__VA_ARGS__)


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_log_ng_h */
