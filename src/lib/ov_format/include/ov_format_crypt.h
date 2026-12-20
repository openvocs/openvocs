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

            magic       8 bytes "OVRECEN2" (or "OVRECENC", see below)
            salt        24 bytes, random
            chunk       up to 1024 bytes of content, and 16 bytes of GCM tag
            ...

        The per-file key is HMAC-SHA256 of the per-file random salt, keyed
        with PBKDF2-HMAC-SHA256 (600000 iterations) of the configured secret,
        as the secret may be a password. Files of the first version, with the
        magic "OVRECENC", used the secret itself as HMAC key: they are read
        still, and never written. The chunk index is used as the 96-bit
        nonce, and the header plus a last-chunk marker are authenticated as AAD.

        A file that does not begin with the magic is read as plaintext unless
        strict encrypted-only mode is requested.

        ------------------------------------------------------------------------
*/
#ifndef ov_format_crypt_h
#define ov_format_crypt_h

#include "ov_format.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/** Opaque reader of an encrypted or plaintext file. */
typedef struct ov_format_crypt_reader ov_format_crypt_reader;

/**
 * Encrypt whatever is written to the format.
 * @param lower an empty format for writing. It is closed with the one returned
 * @param key   any secret, not empty
 * @returns NULL on error, lower is left to the caller then
 */
ov_format *ov_format_crypt_writer(ov_format *lower, const char *key);

/**
 * Open a file, encrypted or not (allows plaintext fallback and crash recovery).
 *
 * WARNING: this opener fails open. A file without the magic is read as
 * plaintext, unauthenticated, and a cut or unfinished encrypted file is read
 * up to its last authenticated chunk. So an attacker who can write the file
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
 *                          encrypted one ("OVRECEN2" or "OVRECENC")
 * @param recovery          if false, open complete files only: the last chunk,
 *                          marked as the last one, is authenticated. A file
 *                          with nothing but the header, cut, or changed at
 *                          its end is refused. If true, such a file is read up
 *                          to its last chunk authenticated, and
 *                          ov_format_crypt_reader_is_complete returns false.
 * @returns NULL on error (errno preserved for system I/O failures)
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

#endif /* ov_format_crypt_h */
