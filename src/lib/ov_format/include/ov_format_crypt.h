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
        @file           ov_format_crypt.h
        @author         Markus Töpfer
        @date           2026-12-16

        Chunked AES-256-GCM authenticated encryption format wrapper and random-
        access reader for recording/media files.

        An encrypted file is written in chunks, each encrypted with AES-256-GCM:
        any part of it can be read without decrypting the rest, and only the
        last chunk is lost if the writer crashes.

            magic       8 bytes "OVRECEN3" (or "OVRECEN2", "OVRECENC", below)
            kdf salt    16 bytes, random (version 3 only)
            salt        24 bytes, random
            chunk       up to 1024 bytes of content, and 16 bytes of GCM tag
            ...

        The per-file key is HMAC-SHA256 of the per-file random salt, keyed
        with PBKDF2-HMAC-SHA256 (600000 iterations) of the configured secret,
        as the secret may be a password. The salt of PBKDF2 is "openvocs
        recording" and the kdf salt of the header: a random one of the
        process which writes, the same for all files it writes with the same
        secret (PBKDF2 runs once per process and secret, not per file; for a
        reader see below). Files of
        version 2, "OVRECEN2" (4.6.x), have no kdf salt: the salt of PBKDF2
        was the constant one only, the same for each installation. Files of
        the first version, with the magic "OVRECENC", used the secret itself
        as HMAC key. Both are read still, and never written. The chunk index
        is used as the 96-bit nonce, and the header (with the kdf salt) plus
        a last-chunk marker are authenticated as AAD.

        Cost of an open: PBKDF2 takes some 50 to 100 ms of CPU time, and
        blocks the thread which opens the file (or creates a writer, the first
        one of a secret). A reader runs it for each kdf salt it does not know:
        the 256 keys used last are kept, a key only once a chunk was
        authenticated with it. So each open of a file which cannot be
        authenticated (made up, damaged, of another key) costs the time again,
        unless its size alone tells that it is not to be opened. Who opens
        files within an event loop, the more so ones of somebody else, opens
        them in a thread of its own. Threads which need the same key at the
        same time wait for the first one of them. A thread is not cancelled
        (pthread_cancel) within an open, but at its next cancellation point
        behind it. A child forked meanwhile finds no lock of this library
        held, but maybe one of OpenSSL (a fork during its first use by another
        thread, or while that one gets an algorithm).

        The version written is version 3, by all releases of 4.8 (LTS): a file of
        any of them is read by any other one. Its format as above, and the ones
        of the versions before, are not changed any more.

        Version 4, "OVRECEN4", is read by 4.8.0 and later but not written, so
        that a release after 4.8 may write it. Releases up to 4.7.0 do not know
        it, and take such a file for plaintext unless it is opened strict. Its
        header names what the versions before have as constants, numbers are
        big-endian:

            magic       8 bytes "OVRECEN4"
            kdf         1 byte, 1: PBKDF2-HMAC-SHA256
            zero        3 bytes, 0
            iterations  4 bytes, of PBKDF2, 100000 to 5000000
            chunk size  4 bytes, content of a chunk, 1024 to 65536
            key id      8 bytes, chosen by the writer to tell its keys from
                        each other, no part of the secret; 0: none. It is told
                        by the message logged if the file cannot be decrypted.
            kdf salt    16 bytes, random
            salt        24 bytes, random
            chunk       up to chunk size bytes of content, and 16 bytes of tag
            ...

        Keys, nonces and AAD are as with version 3: the whole header is part of
        the AAD, nothing of it can be changed unnoticed. Any other value is
        refused with errno ENOTSUP. An open may take 5000000 iterations, some
        0.5 to 1 s, for a file which was made up.

        A file with the magic of any other version, "OVRECEN" and another octet,
        is one of a later release: it is refused with errno ENOTSUP, never read
        as plaintext.

        Any other file is read as plaintext unless strict encrypted-only mode is
        requested.

        ------------------------------------------------------------------------
*/
#ifndef ov_format_crypt_h
#define ov_format_crypt_h

#include "ov_format.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque reader of an encrypted or plaintext file, allocated by the library. */
typedef struct ov_format_crypt_reader ov_format_crypt_reader;

/**
 * Encrypt whatever is written to the format.
 * Once the format was readied (ov_format_get_memory) the file is complete:
 * readied again it stays as it is, further writes are refused.
 * @param lower an empty format for writing. It is closed with the one returned
 * @param key   any secret, not empty
 * @returns NULL on error, lower is left to the caller then
 */
ov_format *ov_format_crypt_writer(ov_format *lower, const char *key);

/**
 * Open a file, encrypted or not (allows plaintext fallback and crash recovery).
 *
 * WARNING: this opener fails open. A file without the magic is read as
 * plaintext, unauthenticated, and a cut or unfinished encrypted file, or one
 * whose end is damaged, is read up to its last authenticated chunk. So an attacker who can write the file
 * can replace or shorten the content unnoticed. Check
 * ov_format_crypt_reader_is_encrypted and ov_format_crypt_reader_is_complete
 * afterwards. Where the content must be the one written, open with
 * ov_format_crypt_reader_open_strict(path, key, true, false): encrypted and
 * complete files only.
 *
 * @param path  file to read
 * @param key   as above, may be NULL for a file which is not encrypted
 * @returns NULL on error
 */
ov_format_crypt_reader *ov_format_crypt_reader_open(const char *path,
                                                    const char *key);

/**
 * Open a file with explicit policy for encryption and crash recovery.
 * @param path              file to read
 * @param key               as above, required if require_encrypted is true
 * @param require_encrypted if true, refuse any file without the magic of an
 *                          encrypted one ("OVRECEN4", "OVRECEN3",
 *                          "OVRECEN2" or "OVRECENC")
 * @param recovery          if false, open complete files only: the last chunk,
 *                          marked as the last one, is authenticated. A file
 *                          with nothing but the header, cut, or changed at
 *                          its end is refused. If true, such a file is read up
 *                          to its last chunk authenticated, and
 *                          ov_format_crypt_reader_is_complete returns false.
 *                          More than one chunk at the end may be damaged (a
 *                          crash of the host): the last good one is searched,
 *                          chunk by chunk within the last 16 MiB and by halves
 *                          before. The first chunk has to be good then, else
 *                          the key is taken for another one.
 * @returns NULL on error (errno preserved for system I/O failures, ENOTSUP for
 *          a version or a header which is not supported, 0 for a file which
 *          cannot be decrypted)
 */
ov_format_crypt_reader *ov_format_crypt_reader_open_strict(
    const char *path, const char *key, bool require_encrypted, bool recovery);

/** @returns NULL */
ov_format_crypt_reader *ov_format_crypt_reader_free(
    ov_format_crypt_reader *self);

/** Bytes of plaintext content. */
uint64_t ov_format_crypt_reader_size(const ov_format_crypt_reader *self);

/**
 * @returns false if the end of the file is missing (unfinished or truncated).
 * Always true for a file which is not encrypted.
 */
bool ov_format_crypt_reader_is_complete(const ov_format_crypt_reader *self);

/** Whether the file is encrypted. */
bool ov_format_crypt_reader_is_encrypted(const ov_format_crypt_reader *self);

/**
 * Read content at @p offset.
 * @returns the bytes read, less than size at EOF only; -1 on read error,
 *          tampering, or wrong key.
 */
ssize_t ov_format_crypt_reader_read(ov_format_crypt_reader *self,
                                    uint64_t offset, uint8_t *buffer,
                                    size_t size);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_format_crypt_h */
