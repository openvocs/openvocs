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
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 *      Set by ov_worm_read, ov_worm_read_file and ov_worm_verify for a file of
 *      another key.
 */
#if defined(EKEYREJECTED)
#define OV_WORM_ERRNO_KEY EKEYREJECTED
#elif defined(EAUTH)
#define OV_WORM_ERRNO_KEY EAUTH
#else
#define OV_WORM_ERRNO_KEY EACCES
#endif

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
 *      The lock is one of the open file description on Linux (3.15), a POSIX
 *      one elsewhere; both exclude each other, so do processes with different
 *      versions of this library. A child which is forked while other threads
 *      write or read finds no lock of this library held by them. The ones of
 *      OpenSSL are another matter: a fork during its first use by another
 *      thread, or while that one gets an algorithm, may leave the child
 *      waiting within OpenSSL. Fork before the threads are started, or use
 *      nothing of this within the child until its exec.
 *      A thread is not cancelled (pthread_cancel) within a function of this
 *      library which locks a store, but at its next cancellation point behind
 *      it.
 *
 *      Change of the key: a store may be continued with another key at any time.
 *      Before the first record a process writes to a file which has some, the
 *      last one of it is checked with @p key (once for each file and key, some
 *      100 ms if it is the one of another process; the store is locked
 *      meanwhile, also after an ov_worm_prepare). If it is not of @p key, the
 *      records go on with the next file of the day (.001 ...), and a warning
 *      is logged. So each file has the records of one key. Keep the former key
 *      as long as its files are kept, they are not readable with the new one.
 *      Processes which write to one store in turns with a key each make a new
 *      file each time. From .900 on a record is appended to a file of another
 *      key instead, with an error logged: that file is not readable with one
 *      key then. Two processes which write to one store with different keys all
 *      the time get there after 900 changes of the key on one day: from then on
 *      the writes still return true, but ov_worm_read_file refuses that file
 *      with each of the keys (EBADMSG). Give each key a store of its own. Versions up to 4.7.0 did
 *      not check the key, their files may have records of several ones: these
 *      are refused by a read with any key (EBADMSG).
 *
 *      A write which was interrupted (crash, disk full) is completed or removed
 *      by the next one, using the files .intent and .enc within @p path.
 *
 *      @p path MUST be a directory of the writing user only (mode 0700): who
 *      may create entries in it can block the files of a day (an entry which
 *      is no regular file under the name of the next part is skipped with an
 *      error logged, the record goes to the part after it) or remove files.
 *      A @p path of another user (also for root), one which group or others
 *      may write to, and a symbolic link are refused (error logged, errno
 *      EPERM). The directory is checked and locked by a descriptor; the files
 *      of the day are opened relative to it. A @p path which is replaced
 *      (renamed) meanwhile fails the write (EPERM). The directories above
 *      @p path SHOULD NOT be writable by others either: .enc and .intent are
 *      written by their path. The strings of the record are wiped before
 *      they are freed. A file of a day which is replaced by a FIFO or
 *      another non-regular file meanwhile fails the write (it never blocks).
 *      A lock (.lock within @p path) which is no regular file fails the
 *      write and the reads of @p path with errno EPERM (EISDIR for a
 *      directory, which cannot be opened to write).
 *
 *      @param path     root directory path for audit log files
 *      @param msg      JSON value to be logged
 *      @param key      non-empty secret key used to authenticate and encrypt
 *      @return         true on success, false on error. errno is EBADMSG if the
 *                      files of @p path are damaged: no further write
 *                      succeeds there. Otherwise it is the one of the system
 *                      call which failed. If .enc, .intent or the record of an
 *                      interrupted write cannot be read (EIO e.g.) nothing is
 *                      written, and each write tries again: this is logged
 *                      once, until it can be read. If it lasts, the caller may
 *                      rename the directory, with no other write or purge of
 *                      it going on (reads may), and begin a new store.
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
 *      After a change of the key within the day the file with the records of the
 *      new one is another one (.001 ...), see ov_worm_log and
 *      ov_worm_read_file.
 *
 *      @param path     root directory path containing audit log files
 *      @param time     UTC date (year/month/day); if `time.year == 0`, today's
 *                      UTC date is used
 *      @param buffer   pointer to output buffer (NULL to allocate, non-NULL to
 *                      fill)
 *      @param bytes    in/out byte count (capacity when `*buffer != NULL`;
 *                      written plaintext bytes on success)
 *      @param key      non-empty secret key used to decrypt and verify
 *      @return         true on success, false on error or tampering, with
 *                      errno set as by ov_worm_read_file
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
 *      change .intent and .enc as well. If one of these cannot be read (EIO
 *      e.g.) the records are read without the check of the end, with a warning
 *      logged once, and ov_worm_verify fails with that error.
 *
 *      @param path     full path to the WORM audit log file
 *      @param buffer   pointer to output buffer (NULL to allocate, non-NULL to
 *                      fill)
 *      @param bytes    in/out byte count (capacity when `*buffer != NULL`;
 *                      written plaintext bytes on success)
 *      @param key      non-empty secret key used to decrypt and verify
 *      @return         true on success, false on error or tampering. errno is
 *                      then
 *                      - OV_WORM_ERRNO_KEY: neither the first nor the last
 *                        record is of @p key. The file is one of another key,
 *                        or both were changed: this is not to be told, never
 *                        take such a file for a good one.
 *                      - EBADMSG: the file, .intent or .enc was changed, cut
 *                        or damaged, or has records of several keys
 *                      - ENOTSUP: a record has the format of a later version
 *                        of openvocs, which may read it. Or its version was
 *                        changed: this is not to be told, never take such a
 *                        file for a good one.
 *                      - ENOBUFS: the buffer is too small
 *                      - EINVAL: a parameter is missing or not valid
 *                      - EFBIG: the file is larger than any written
 *                      - EPERM: it is no regular file, or .lock is none
 *                      - else the one of the system call which failed (ENOENT:
 *                        there is no such file, EACCES, EIO, ENOMEM ...)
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
 *      The store may be written to and purged meanwhile: the files which are
 *      there at the start are verified, without the ones removed since. The
 *      store is locked while one of them is read, not in between.
 *
 *      A store with files of several keys (the key was changed) is never valid
 *      with one of them: the files of @p key are verified, and that they and the
 *      others follow each other, as far as this can be told without the other
 *      key. If nothing is wrong with that the result is false with errno
 *      OV_WORM_ERRNO_KEY. So it is to be called with each of the keys: with
 *      EBADMSG for one of them the store was changed. Not noticed is a missing
 *      file next to one of another key, nor a change of a file whose first and
 *      last record are of none of the keys.
 *
 *      @param path     directory path containing audit log files
 *      @param key      non-empty secret key used to decrypt and verify
 *      @param complete (optional) set to true if the first record ever written
 *                      is there, to false if not or with an error
 *      @return         true if nothing is wrong, false on error or tampering.
 *                      errno as by ov_worm_read_file, EBADMSG also if files
 *                      are missing or do not follow each other, and EAGAIN if
 *                      this could not be told as the store was written to all
 *                      the time (without .intent, or after interrupted writes
 *                      only: else the records written since are left out).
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
 *      Files `.enc.tmp.*`, left by a write which was interrupted by a crash,
 *      are removed as well, whatever their age.
 *
 *      The file written last may be the one in use: it stays with @p days 0, and
 *      as long as other files are kept.
 *
 *      @param path     directory path containing audit log files
 *      @param days     retention period in days (must be >= 0)
 *      @return         true if the directory was scanned and all expired files
 *                      but this one were removed, false on error
 */
bool ov_worm_purge_old_logs(const char *path, int days);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_worm_h */
