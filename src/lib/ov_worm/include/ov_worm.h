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
        @file           ov_worm.h
        @author         Töpfer, Markus

        @date           2026-12-01

        Write Once Read Many (WORM) authenticated, hash-chained audit log.

        ------------------------------------------------------------------------
*/
#ifndef ov_worm_h
#define ov_worm_h

#include <ov_base/ov_time.h>
#include <ov_value/ov_value.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 *      Append a structured JSON value to today's UTC WORM audit log file.
 *
 *      Each entry is wrapped with a UTC timestamp and a SHA-256 hash chain
 *      link to the previous record, encrypted with AES-256-GCM using a key
 *      derived from @p key, and appended to `<path>/audit_YYYY-MM-DD.log`.
 *
 *      The AES key is PBKDF2-HMAC-SHA256 of @p key (600000 iterations) with
 *      a random salt, which is part of each record. All records written by a
 *      process have the same salt: the derivation takes a noticeable time
 *      (some 100 ms), and is done once per process and key, with the first
 *      record or by ov_worm_prepare. Records of former versions (one SHA-256
 *      of @p key) are still read; a file may hold both.
 *      Once this file has 128 MB, or records of 64 salts (processes) and this
 *      one is not among them, the next ones are `audit_YYYY-MM-DD.log.001`
 *      and so on, see ov_worm_read_file. A file is not continued once there
 *      is a record in another one.
 *
 *      On Linux each file is made append-only (FS_APPEND_FL) on a best
 *      effort basis: this needs CAP_LINUX_IMMUTABLE and file system support.
 *      Without, the files are written all the same and a warning is logged
 *      once per process. Integrity then rests on the hash chain only.
 *
 *      Thread-safe and multi-process-safe via mutex and advisory file locking.
 *      A write which was interrupted (crash, disk full) is completed or removed
 *      by the next one, using the files .intent and .enc within @p path.
 *
 *      @param path     root directory path for audit log files
 *      @param msg      JSON value to be logged
 *      @param key      non-empty secret key used to authenticate and encrypt
 *      @return         true on success, false on error. errno is EBADMSG if the
 *                      files of @p path are damaged: no further write
 *                      succeeds there.
 */
bool ov_worm_log(const char *path, const ov_value *msg, const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Derive the AES key of @p key now, and not with the first record. To be
 *      called at the start by whoever logs within an event loop, which would
 *      be blocked for some 100 ms otherwise.
 *
 *      @param key      key of the records to be written
 *      @return         true on success, false on error
 */
bool ov_worm_prepare(const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Append a plain string message to today's UTC WORM audit log file.
 *
 *      Wraps @p message as `{"message": "<message>"}` and logs it via
 *      ov_worm_log() to `<path>/audit_YYYY-MM-DD.log`.
 *
 *      @param path     root directory path for audit log files
 *      @param message  NUL-terminated message string to be logged
 *      @param key      non-empty secret key used to authenticate and encrypt
 *      @return         true on success, false on error
 */
bool ov_worm_write(const char *path, const char *message, const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Read, decrypt, and verify the WORM audit log for a given UTC date (the
 *      first file of this date).
 *
 *      Operates in FILL / CREATE mode:
 *      - If `*buffer == NULL`, a NUL-terminated buffer is allocated (caller
 *        must free it) and `*bytes` receives the decrypted byte length.
 *      - If `*buffer != NULL`, `*bytes` must specify the buffer capacity on
 *        entry; on success `*buffer` is filled and `*bytes` is updated to the
 *        decrypted byte length.
 *
 *      Fails closed if authentication (AES-256-GCM) or the intra-file SHA-256
 *      hash chain verification fails. A file with records of more than 64
 *      salts, or of more than 1200000 PBKDF2 iterations, is refused: each one
 *      costs a key derivation.
 *
 *      @param path     root directory path containing audit log files
 *      @param time     UTC date (year/month/day); if `time.year == 0`, today's
 *                      UTC date is used
 *      @param buffer   pointer to output buffer (NULL to allocate, non-NULL to
 *                      fill)
 *      @param bytes    in/out byte count (capacity when `*buffer != NULL`;
 *                      written plaintext bytes on success)
 *      @param key      non-empty secret key used to decrypt and verify
 *      @return         true on success, false on error or tampering
 */
bool ov_worm_read(const char *path, ov_time time, uint8_t **buffer,
                  size_t *bytes, const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Read, decrypt, and verify a specific WORM audit log file.
 *
 *      Operates in FILL / CREATE mode (see ov_worm_read()) and verifies both
 *      per-record AES-256-GCM tags and the intra-file SHA-256 hash chain.
 *
 *      Records cut off at the end of the file written last are noticed by the
 *      files .intent and .enc next to it. A former file which was cut, or removed,
 *      is noticed by ov_worm_verify only. Not noticed is whoever is able to
 *      change .intent and .enc as well.
 *
 *      @param path     full path to the WORM audit log file
 *      @param buffer   pointer to output buffer (NULL to allocate, non-NULL to
 *                      fill)
 *      @param bytes    in/out byte count (capacity when `*buffer != NULL`;
 *                      written plaintext bytes on success)
 *      @param key      non-empty secret key used to decrypt and verify
 *      @return         true on success, false on error or tampering
 */
bool ov_worm_read_file(const char *path, uint8_t **buffer, size_t *bytes,
                       const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Verify all files of a directory: each one as ov_worm_read_file does, and
 *      that they follow each other. So records cut off at the end of a former
 *      file are noticed, and files which are missing in between.
 *
 *      The oldest files are removed after some time (ov_worm_purge_old_logs):
 *      that some of them are gone is no error. It is told by @p complete, for
 *      stores which are kept for ever.
 *
 *      @param path     directory path containing audit log files
 *      @param key      non-empty secret key used to decrypt and verify
 *      @param complete (optional) set to true if the first record ever written
 *                      is there, to false if not or with an error
 *      @return         true if nothing is wrong, false on error or tampering
 */
bool ov_worm_verify(const char *path, const char *key, bool *complete);

/*----------------------------------------------------------------------------*/

/**
 *      Remove a WORM file, clearing the Linux append-only attribute if set.
 *
 *      @param name     path of the WORM file to remove
 *      @return         true on success, false on error
 */
bool ov_worm_remove_file(const char *name);

/*----------------------------------------------------------------------------*/

/**
 *      Remove `audit_YYYY-MM-DD.log` files (and the numbered ones) which were
 *      written for the last time more than @p days days ago.
 *
 *      @param path     directory path containing audit log files
 *      @param days     retention period in days (must be >= 0)
 *      @return         true if the directory was scanned and all expired files
 *                      were removed, false on error
 */
bool ov_worm_purge_old_logs(const char *path, int days);

#endif /* ov_worm_h */
