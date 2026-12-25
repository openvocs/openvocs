/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_file.h
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-07-23

        @ingroup        ov_base

        @brief          Definition of some standard base file access functions.


        ------------------------------------------------------------------------
*/
#ifndef ov_file_h
#define ov_file_h

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

#define OV_FILE_IS_DIR "file is directory"        /**< Error message when target path is a directory. */
#define OV_FILE_COULD_NOT_READ "could not read"   /**< Error message when reading a file fails. */
#define OV_FILE_UNKNOWN_ERROR "unknown error"     /**< Error message for an unspecified file error. */
#define OV_FILE_ACCESS_FAILED "no access"         /**< Error message when file access is denied. */

/*----------------------------------------------------------------------------*/

/** Result state returned by file read and write operations. */
typedef enum {

    OV_FILE_ERROR,        /**< General error (unspecific, no log). */
    OV_FILE_FAILURE,      /**< Failure during processing (error logged). */
    OV_FILE_NOT_FOUND,    /**< File not found. */
    OV_FILE_NO_ACCESS,    /**< Access denied. */
    OV_FILE_MEMORY_ERROR, /**< Memory error (e.g. buffer too small or OOM). */
    OV_FILE_SUCCESS       /**< Operation completed successfully. */

} ov_file_handle_state;

/*----------------------------------------------------------------------------*/

/**
 * Checks whether `path` is an entity in the file system or not.
 * It needs not be a file, just anything that lives within the file system
 * identified by `path`.
 */
bool ov_file_exists(char const *path);

/*----------------------------------------------------------------------------*/

/**
        Check if a file is readable.

        @param path     path to file
        @returns        NULL on success
                        errormsg on error
*/
const char *ov_file_read_check(const char *restrict path);

/*----------------------------------------------------------------------------*/

/**
        Check if a file is readable,
        and return bytes of the file.

        @param path     path to file
        @returns        bytes of file on success
                        -1 on error
*/
ssize_t ov_file_read_check_get_bytes(const char *restrict path);

/*----------------------------------------------------------------------------*/

/**
        Read the RAW file content to buffer of size.

        This function operations in FILL / CREATE mode.

                (A)     If some buffer is provided at *buffer,
                        the buffer will be filled,
                        if *size is big enough for the file content. It is
                        terminated with 0 only if there is room for it.

                (B)     If *buffer is NULL the buffer will be created
                        to hold the file size content, terminated with 0.

        @param path     (mandatory) path to file to read
        @param buffer   (mandatory) pointer to buffer
        @param size     (mandatory) pointer to size of buffer, will be
                        set to content size of the file

        @return OV_FILE_SUCCESS if the full file was read.
*/
ov_file_handle_state ov_file_read(const char *path, uint8_t **buffer,
                                  size_t *size);

/*----------------------------------------------------------------------------*/

/**
        Read the RAW file content to buffer of size.

        This function operations in FILL / CREATE mode.

                (A)     If some buffer is provided at *buffer,
                        the buffer will be filled,
                        if *size is big enough for the file content.

                (B)     If *buffer is NULL the buffer will be created
                        to hold the file size content.

        @param path     (mandatory) path to file to read
        @param buffer   (mandatory) pointer to buffer
        @param size     (mandatory) pointer to size of buffer, will be
                        set to the number of bytes read
        @param from     offset of the first byte to read
        @param to       offset BEHIND the last byte to read (exclusive),
                        0 to read up to the end of the file.
                        NOTE the last byte of a HTTP range is inclusive.
        @param all      (mandatory) will be set to the size of the file

        @return OV_FILE_SUCCESS if the bytes [from, to) were read.
                A range which is not within the file is a failure,
                as is a path which is no regular file.
*/
ov_file_handle_state ov_file_read_partial(const char *path, uint8_t **buffer,
                                          size_t *size, size_t from, size_t to,
                                          size_t *all);

/*----------------------------------------------------------------------------*/

/**
        Read a regular file up to a maximum allowed byte size.

        Behaves like ov_file_read(), but rejects files larger than max_bytes
        before allocating memory when max_bytes > 0.

        @param path      (mandatory) path to file to read
        @param buffer    (mandatory) pointer to buffer
        @param size      (mandatory) pointer to size of buffer, set to bytes read
        @param max_bytes maximum allowed file size in bytes (0 = unlimited)

        @return OV_FILE_SUCCESS on success, OV_FILE_FAILURE if the file exceeds
                max_bytes or cannot be read, OV_FILE_MEMORY_ERROR on OOM.
*/
ov_file_handle_state ov_file_read_max(const char *path, uint8_t **buffer,
                                      size_t *size, size_t max_bytes);

/*----------------------------------------------------------------------------*/

/**
        Write some RAW content to a file.

        @param path     path to write to
        @param buffer   buffer to write
        @param size     size of the buffer to write
        @param mode     write mode to use ("w", "w+", "wx", "a", "a+", "r+"),
                        NULL is "w"

        A new file is created with mode 0644 (minus the umask), so it is
        readable by everyone. Use a umask or chmod for secret content.
        Symbolic links are not followed, only regular files are written.

        @return OV_FILE_SUCCESS if the full file was written.
*/
ov_file_handle_state ov_file_write(const char *path, const uint8_t *buffer,
                                   size_t size, const char *mode);

/*----------------------------------------------------------------------------*/

/**
        Replace the content of a file atomically: a reader, or a crash, sees
        the former content or the new one, never a part of it - except for
        the fallback below.

        The content is written to a file next to it (path.tmp.PID.N),
        synced, and renamed to path. A new file gets mode 0644 (minus the
        umask), as with ov_file_write. An existing file keeps its mode, owner,
        group and its access ACL (Linux, macOS), but no other extended
        attributes.

        It falls back to writing in place as ov_file_write(path, ..., "w")
        does (but synced), if no file next to it can be created for want of permission or
        because of the path (EACCES, EPERM, EROFS, ENAMETOOLONG), the file has
        more (hard) links, or the owner, group, ACL or mode of the existing
        file cannot be set on the new one. Not atomic then: the file is truncated
        first, a reader or a crash may see it empty or in part, and it is lost
        if there is no space for the new content. The return value is the same
        in both cases; the fallback is logged as a warning, with its reason. A
        caller which needs the replacement atomic must make sure none of these
        holds (e.g. a writable directory of its own). A crash may leave the
        file next to it behind.

        A file system which has no fsync (EINVAL, ENOTSUP) is no error.

        Any other error (no space, quota or inodes left, too many open files,
        I/O error) is OV_FILE_FAILURE, with errno set: the existing file is
        left as it was.

        Symbolic links are not followed, only a regular file is replaced.

        Secrets (keys, passwords, tokens): a new file is readable by others
        unless the umask says otherwise, from its first byte on. Create the
        file with a narrow mode first (e.g. open() with O_CREAT and 0600, or
        chmod an empty one), its mode is kept then - or set a umask of 077
        around the call.

        @param path     path to write to
        @param buffer   buffer to write
        @param size     size of the buffer to write

        @return OV_FILE_SUCCESS if the full file was written.
*/
ov_file_handle_state ov_file_write_atomic(const char *path,
                                          const uint8_t *buffer, size_t size);

/******************************************************************************
 *                                Low-Level IO
 ******************************************************************************/

/** Byte order mode for low-level integer reads. */
typedef enum {

    OV_FILE_RAW,           /**< Read bytes without byte-order conversion. */
    OV_FILE_LITTLE_ENDIAN, /**< Interpret source bytes as little-endian. */
    OV_FILE_BIG_ENDIAN,    /**< Interpret source bytes as big-endian. */
    OV_FILE_SWAP_BYTES     /**< Always swap byte order. */

} ov_file_byteorder;

/**
 * Read a 16 bit value from rd_ptr.
 *
 * @param out pointer to write 16 bit value to
 * @param rd_ptr pointer to read raw bytes from. Will be propagated when read.
 * @param length number of bytes readable from rd_ptr. Will be decreased by
 * number of read bytes.
 * @param byte_order
 */
bool ov_file_get_16(uint16_t *out, uint8_t **rd_ptr, size_t *length,
                    ov_file_byteorder byte_order);

/*----------------------------------------------------------------------------*/

/**
 * Read a 32 bit value from rd_ptr.
 *
 * @param out pointer to write 16 bit value to
 * @param rd_ptr pointer to read raw bytes from. Will be propagated when read.
 * @param length number of bytes readable from rd_ptr. Will be decreased by
 * number of read bytes.
 * @param byte_order
 */
bool ov_file_get_32(uint32_t *out, uint8_t **rd_ptr, size_t *length,
                    ov_file_byteorder byte_order);

/*----------------------------------------------------------------------------*/

/**
 * Write a 16 bit value to write_ptr
 *
 * It does not take a byteorder argument, because it is easy to coerce
 * with OV_SWAP_16 / OV_H16TOLE / OV_H16TOBE macros:
 *
 * // Write 126 as 16 bit BIG ENDIAN
 * ov_file_write_16(&ptr, &length, OV_H16TOBE(126));
 *
 */
bool ov_file_write_16(uint8_t **write_ptr, size_t *length, uint16_t value);

/*----------------------------------------------------------------------------*/

/**
 * Write a 32 bit value to write_ptr
 *
 * It does not take a byteorder argument, because it is easy to coerce
 * with OV_SWAP_32 / OV_H32TOLE / OV_H32TOBE macros:
 *
 * // Write 126 as 32 bit BIG ENDIAN
 * ov_file_write_32(&ptr, &length, OV_H32TOBE(126));
 */
bool ov_file_write_32(uint8_t **write_ptr, size_t *length, uint32_t value);

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_file_h */
