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
        @file           ov_file.c
        @author         Markus Toepfer

        @date           2019-07-23

        @ingroup        ov_base

        @brief          Implementation of standard base file access functions.


        ------------------------------------------------------------------------
*/
#include "../../include/ov_file.h"

#include <stdbool.h>
#include <unistd.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "../../include/ov_dir.h"
#include "../../include/ov_utils.h"
#include <errno.h>
#include <limits.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_log/ov_log.h>
#include <stdatomic.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

bool ov_file_exists(char const *path) {

    if (0 == path)
        return false;

    return 0 == access(path, F_OK);
}

/*----------------------------------------------------------------------------*/

const char *ov_file_read_check(const char *restrict path) {

    struct stat statbuf = {0};
    errno = 0;

    /* Never pass 0 pointers to system calls except explicitly allowed */
    if (0 == path)
        return OV_FILE_ACCESS_FAILED;

    /* Open directly (O_NONBLOCK avoids blocking on a FIFO without a writer)
     * and inspect the open descriptor with fstat() to eliminate TOCTOU. */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) {
        if ((ENOENT == errno) || (ENOTDIR == errno))
            return OV_FILE_ACCESS_FAILED;
        return OV_FILE_COULD_NOT_READ;
    }

    if (0 != fstat(fd, &statbuf)) {
        int err = errno;
        close(fd);
        static _Thread_local char errbuf[128] = {0};
        return ov_arch_strerror(err, errbuf, sizeof(errbuf));
    }

    close(fd);

    mode_t mode = statbuf.st_mode & S_IFMT;

    if (mode == S_IFDIR) {
        /* Is special, because open(2) works on dirs */
        return OV_FILE_IS_DIR;
    }

    if ((mode == S_IFREG) || (mode == S_IFIFO)) {
        return 0;
    }

    return OV_FILE_UNKNOWN_ERROR;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_file_read_check_get_bytes(const char *restrict path) {

    struct stat statbuf = {0};
    errno = 0;

    /* Never pass 0 pointers to system calls except explicitly allowed */
    if (0 == path)
        return -1;

    /* Open directly with O_NONBLOCK and inspect via fstat() to avoid TOCTOU */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd)
        return -1;

    if (0 != fstat(fd, &statbuf)) {
        close(fd);
        return -1;
    }

    close(fd);

    mode_t mode = statbuf.st_mode & S_IFMT;

    if ((mode == S_IFREG) || (mode == S_IFIFO))
        return (ssize_t)statbuf.st_size;

    return -1;
}

/*----------------------------------------------------------------------------*/

/* Open a regular file to read it.
 *
 * The content of a file is read by its size, which only a regular file
 * has. A FIFO passes a check for read access, and fopen waits for a
 * writer, forever if there is none. The type is checked at the open file,
 * not at the path, which may be something else by then. */
static FILE *open_regular_file(const char *path) {

    struct stat statbuf = {0};

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) {
        char errbuf[128] = {0};
        ov_log_error("READ, file (%s) could not open: %s.", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return NULL;
    }

    if ((0 != fstat(fd, &statbuf)) || !S_ISREG(statbuf.st_mode)) {

        ov_log_error("READ, file (%s) is no regular file.", path);
        close(fd);
        return NULL;
    }

    FILE *fp = fdopen(fd, "r");
    if (!fp)
        close(fd);

    return fp;
}

/*----------------------------------------------------------------------------*/

ov_file_handle_state ov_file_read_max(const char *path, uint8_t **buffer,
                                      size_t *size, size_t max_bytes) {

    ov_file_handle_state state = OV_FILE_ERROR;

    bool created = false;

    FILE *fp = NULL;

    if (!path || !buffer || !size)
        goto error;

    fp = open_regular_file(path);
    if (!fp) {
        state = OV_FILE_FAILURE;
        goto error;
    }

    size_t filesize = 0;
    size_t read = 0;
    size_t sz = 0;

    uint8_t *buf = NULL;

    if (fseek(fp, 0L, SEEK_END) != 0) {

        ov_log_error("READ, file (%s) "
                     "could not find EOF",
                     path);

        state = OV_FILE_FAILURE;
        goto error;
    }

    /* A negative long is the error of ftell, not (int)filesize == -1: a
     * file of 4 GiB - 1 is no error. */
    long end = ftell(fp);

    if (0 > end) {

        ov_log_error("READ, file (%s) "
                     "could not read file size.",
                     path);

        state = OV_FILE_FAILURE;
        goto error;
    }

    filesize = (size_t)end;
    if ((max_bytes > 0) && (filesize > max_bytes)) {
        ov_log_error("READ, file (%s) exceeds max size (%zu > %zu).", path,
                     filesize, max_bytes);
        state = OV_FILE_FAILURE;
        goto error;
    }
    if (filesize > SIZE_MAX - 3) {
        state = OV_FILE_MEMORY_ERROR;
        goto error;
    }
    sz = filesize + 2;

    if (*buffer) {

        if (*size < filesize) {
            state = OV_FILE_MEMORY_ERROR;
            goto error;
        }

        // terminated if there is room for it
        if (*size < sz)
            sz = *size;

    } else {

        *buffer = calloc(sz + 1, sizeof(uint8_t));
        if (!*buffer) {
            state = OV_FILE_MEMORY_ERROR;
            goto error;
        }

        created = true;
    }

    buf = *buffer;

    if (!created)
        memset(buf, 0, sz);

    if (fseek(fp, 0L, SEEK_SET) != 0) {

        ov_log_error("READ, file (%s) "
                     "could not get back to start.",
                     path);

        state = OV_FILE_FAILURE;
        goto error;
    }

    read = fread(buf, sizeof(char), filesize, fp);

    if (read != filesize) {

        ov_log_error("READ, file (%s) "
                     "could not read file.",
                     path);

        state = OV_FILE_FAILURE;
        goto error;
    }

    fclose(fp);
    *size = filesize;
    return OV_FILE_SUCCESS;
error:
    if (created && buffer) {
        free(*buffer);
        *buffer = NULL;
    }

    if (fp)
        fclose(fp);
    return state;
}

/*----------------------------------------------------------------------------*/

ov_file_handle_state ov_file_read(const char *path, uint8_t **buffer,
                                  size_t *size) {
    return ov_file_read_max(path, buffer, size, 0);
}

/*----------------------------------------------------------------------------*/

ov_file_handle_state ov_file_read_partial(const char *path, uint8_t **buffer,
                                          size_t *size, size_t from, size_t to,
                                          size_t *all) {

    /* Reads the bytes [from, to) of the file, to == 0 means up to the end.
     *
     * from and to come from HTTP Range headers, so the range is checked
     * against the file before the size is calculated: from > to (or from
     * behind the end of the file with to == 0) would make the size wrap
     * around to nearly SIZE_MAX. */

    ov_file_handle_state state = OV_FILE_ERROR;

    bool created = false;

    FILE *fp = NULL;

    if (!path || !buffer || !size || !all)
        goto error;

    fp = open_regular_file(path);
    if (!fp) {
        state = OV_FILE_FAILURE;
        goto error;
    }

    state = OV_FILE_FAILURE;

    if (0 != fseek(fp, 0L, SEEK_END)) {

        ov_log_error("READ, file (%s) "
                     "could not find EOF",
                     path);
        goto error;
    }

    long end = ftell(fp);

    if (0 > end) {

        ov_log_error("READ, file (%s) "
                     "could not read file size.",
                     path);
        goto error;
    }

    size_t filesize = (size_t)end;

    if (0 == to)
        to = filesize;

    if ((from > to) || (to > filesize)) {

        ov_log_error("READ, file (%s) "
                     "range %zu - %zu not within file of %zu bytes.",
                     path, from, to, filesize);
        goto error;
    }

    size_t sz = to - from;

    if (*buffer) {

        if (*size < sz) {
            state = OV_FILE_MEMORY_ERROR;
            goto error;
        }

    } else {

        *buffer = calloc(sz + 1, sizeof(uint8_t));
        if (!*buffer) {
            state = OV_FILE_MEMORY_ERROR;
            goto error;
        }

        created = true;
    }

    uint8_t *buf = *buffer;

    if (!created)
        memset(buf, 0, sz);

    if (0 != fseek(fp, (long)from, SEEK_SET)) {

        ov_log_error("READ, file (%s) "
                     "could not get to start of range.",
                     path);
        goto error;
    }

    if (sz != fread(buf, sizeof(char), sz, fp)) {

        ov_log_error("READ, file (%s) "
                     "could not read file.",
                     path);
        goto error;
    }

    fclose(fp);

    *size = sz;
    *all = filesize;
    return OV_FILE_SUCCESS;
error:
    if (created && buffer) {
        free(*buffer);
        *buffer = NULL;
    }

    if (fp)
        fclose(fp);
    return state;
}

/*----------------------------------------------------------------------------*/

ov_file_handle_state ov_file_write(const char *path, const uint8_t *buffer,
                                   size_t size, const char *mode) {

    ov_file_handle_state state = OV_FILE_ERROR;
    FILE *fp = NULL;

    if (!path || !buffer || size < 1)
        goto error;

    if (!mode)
        mode = "w";

    int flags = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    bool plus = (NULL != strchr(mode, '+'));
    const char *fdopen_mode = NULL;

    if ('w' == mode[0]) {
        flags |= (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
        if (NULL != strchr(mode, 'x'))
            flags |= O_EXCL;
        fdopen_mode = plus ? "w+" : "w";
    } else if ('a' == mode[0]) {
        flags |= (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
        fdopen_mode = plus ? "a+" : "a";
    } else if (('r' == mode[0]) && plus) {
        flags |= O_RDWR;
        fdopen_mode = "r+";
    } else {
        ov_log_error("WRITE, file (%s), unsupported mode (%s)", path, mode);
        return OV_FILE_FAILURE;
    }

    int fd = open(path, flags, 0644);
    if (fd >= 0) {
        struct stat statbuf = {0};
        if ((0 != fstat(fd, &statbuf)) || !S_ISREG(statbuf.st_mode)) {
            ov_log_error("WRITE, file (%s) is no regular file", path);
            close(fd);
            return OV_FILE_FAILURE;
        }
        int cur_flags = fcntl(fd, F_GETFL, 0);
        if ((0 <= cur_flags) && (0 != (cur_flags & O_NONBLOCK))) {
            (void)fcntl(fd, F_SETFL, cur_flags & ~O_NONBLOCK);
        }
        fp = fdopen(fd, fdopen_mode);
        if (!fp) {
            close(fd);
        }
    }

    size_t count = 0;

    if (fp != NULL) {

        count = fwrite(buffer, sizeof(char), size, fp);

        if (count == size) {

            state = OV_FILE_SUCCESS;

        } else {

            ov_log_error("WRITE, file (%s), "
                         "could not write all bytes, wrote %zu/%zu",
                         path, count, size);

            state = OV_FILE_FAILURE;
        }

    } else {

        ov_log_error("WRITE, file (%s), "
                     "could not open path for write",
                     path);

        return OV_FILE_FAILURE;
    }

    /* Buffered content is written at fclose: a write to a full device
     * fails there, fwrite only fills the buffer. */

    if (0 != fclose(fp)) {

        if (OV_FILE_SUCCESS == state) {
            char errbuf[128] = {0};
            ov_log_error("WRITE, file (%s), could not write: %s", path,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        }

        state = OV_FILE_FAILURE;
    }

    return state;

error:
    return state;
}

/*----------------------------------------------------------------------------*/

#if defined(__APPLE__)
#include <sys/acl.h>
#elif defined(__linux__)
#include <sys/xattr.h>
#endif

/*----------------------------------------------------------------------------*/

/* write and fsync, variables for the tests only */
static ssize_t (*g_write)(int fd, const void *data, size_t size) = write;
static int (*g_fsync)(int fd) = fsync;

static bool write_fd_all(int fd, const uint8_t *buffer, size_t size) {

    size_t written = 0;

    while (written < size) {

        ssize_t n = g_write(fd, buffer + written, size - written);

        if (0 < n) {
            written += (size_t)n;
        } else if ((0 > n) && (EINTR == errno)) {
            continue;
        } else {
            // nothing written, and no error said: errno was the one before
            if (0 == n)
                errno = EIO;
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A file system without fsync (EINVAL, ENOTSUP) is no error: with the file next
 * to it the content was not written at all there, in place there is no other
 * one left which could be kept instead */
static int sync_file(int fd) {

    if (0 == g_fsync(fd))
        return 0;

    return ((EINVAL == errno) || (ENOTSUP == errno) || (EOPNOTSUPP == errno))
               ? 0
               : -1;
}

/*----------------------------------------------------------------------------*/

/* Names of the files next to the ones replaced, unique within the process */
static atomic_uint g_write_atomic_counter = 0;

/* If not 0 the file next to the one written cannot be created, with this
 * errno (for the tests only) */
static int g_test_open_error = 0;

/* Whether no file next to the one written can be created, whatever is freed
 * or tried again: then the file itself may be writable still. Any other error
 * (ENOSPC, EDQUOT, EMFILE, ENFILE, ENOMEM, EIO) says nothing of the kind: the
 * file was truncated, and its content was lost if there was no space. */
static bool no_file_next_to(int error) {

    return (EACCES == error) || (EPERM == error) || (EROFS == error) ||
           (ENAMETOOLONG == error);
}

/* The same for the owner or mode of the one next to it: also a file system
 * without them, or an owner unknown to the user namespace (EINVAL) */
static bool not_to_be_kept(int error) {

    return no_file_next_to(error) || (EINVAL == error) || (ENOSYS == error) ||
           (ENOTSUP == error) || (EOPNOTSUPP == error);
}

/* If not 0 the ACL cannot be copied, with this errno (for the tests only) */
static int g_test_acl_error = 0;

/* Give the file fd, which is not renamed to path yet, the access ACL of path,
 * and none if path has none: fd may have got one of the default ACL of the
 * directory. Without it the users of the ACL were lost, and the group got the
 * rights of the mask of the ACL, which is what the mode of path shows for it.
 *
 * Linux: the ACL is an extended attribute, copied as it is (no libacl).
 * macOS: part of the system library. Elsewhere there is nothing to be done.
 *
 * @returns 0, or the errno */
static int copy_acl(const char *path, int fd) {

    if (0 != g_test_acl_error)
        return g_test_acl_error;

#if defined(__linux__)

    static const char name[] = "system.posix_acl_access";

    // the size, then the value: tried again if it grew meanwhile
    for (size_t i = 0; i < 10; i++) {

        ssize_t size = lgetxattr(path, name, NULL, 0);

        if (0 > size) {

            if ((ENODATA != errno) && (ENOTSUP != errno))
                return errno;

            // none, or no ACLs at all there
            if ((0 == fremovexattr(fd, name)) || (ENODATA == errno) ||
                (ENOTSUP == errno))
                return 0;

            return errno;
        }

        uint8_t *acl = malloc((size_t)size + 1);
        if (!acl)
            return ENOMEM;

        size = lgetxattr(path, name, acl, (size_t)size);
        int error = (0 > size) ? errno : 0;

        if ((0 == error) && (0 != fsetxattr(fd, name, acl, (size_t)size, 0)))
            error = errno;

        free(acl);

        if ((ERANGE != error) && (ENODATA != error))
            return error;
    }

    return EAGAIN;

#elif defined(__APPLE__)

    errno = 0;
    acl_t acl = acl_get_link_np(path, ACL_TYPE_EXTENDED);

    if (!acl) {

        if ((ENOENT != errno) && (ENOTSUP != errno))
            return errno;

        // none: neither has the file next to it, unless it inherited one
        acl_t inherited = acl_get_fd(fd);
        if (!inherited)
            return 0;
        acl_free(inherited);

        acl = acl_init(1);
        if (!acl)
            return errno;
    }

    int error = (0 == acl_set_fd(fd, acl)) ? 0 : errno;
    acl_free(acl);
    return error;

#else

    (void)path;
    (void)fd;
    return 0;

#endif
}

/* Nothing was changed: the content of path is the one before */
static ov_file_handle_state write_atomic_failed(const char *path, int error) {

    char errbuf[128] = {0};
    ov_log_error("WRITE, file (%s), could not write: %s - it is left as it was",
                 path, ov_arch_strerror(error, errbuf, sizeof(errbuf)));
    errno = error;
    return OV_FILE_FAILURE;
}

/* The fallback of ov_file_write_atomic: not atomic, and said so */
static ov_file_handle_state write_in_place(const char *path,
                                           const uint8_t *buffer, size_t size,
                                           const char *reason) {

    ov_log_warning("WRITE, file (%s) written in place, not atomically: %s",
                   path, reason);

    // opened as ov_file_write does, but synced as the file next to it is
    int fd = open(path,
                  O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC |
                      O_NONBLOCK,
                  0644);
    struct stat st = {0};
    int error = 0;

    if ((0 > fd) || (0 != fstat(fd, &st)))
        error = errno;
    else if (!S_ISREG(st.st_mode))
        error = EPERM;

    if (0 == error) {

        int flags = fcntl(fd, F_GETFL, 0);
        if ((0 <= flags) && (0 != (flags & O_NONBLOCK)))
            (void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);

        if (!write_fd_all(fd, buffer, size))
            error = errno;
        else if (0 != sync_file(fd))
            error = errno;
    }

    if ((0 <= fd) && (0 != close(fd)) && (0 == error))
        error = errno;

    if (0 == error)
        return OV_FILE_SUCCESS;

    char errbuf[128] = {0};
    ov_log_error("WRITE, file (%s), could not write in place: %s", path,
                 ov_arch_strerror(error, errbuf, sizeof(errbuf)));
    errno = error;
    return OV_FILE_FAILURE;
}

ov_file_handle_state ov_file_write_atomic(const char *path,
                                          const uint8_t *buffer, size_t size) {

    if (!path || !path[0] || !buffer || size < 1)
        return OV_FILE_ERROR;

    struct stat old = {0};
    bool exists = (0 == lstat(path, &old));

    if (!exists && (ENOENT != errno)) {
        char errbuf[128] = {0};
        ov_log_error("WRITE, file (%s): %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return OV_FILE_FAILURE;
    }

    if (exists && !S_ISREG(old.st_mode)) {
        ov_log_error("WRITE, file (%s) is no regular file", path);
        return OV_FILE_FAILURE;
    }

    char dir[PATH_MAX] = {0};
    const char *slash = strrchr(path, '/');
    int n = 0;

    if (!slash) {
        n = snprintf(dir, sizeof(dir), ".");
    } else if (slash == path) {
        n = snprintf(dir, sizeof(dir), "/");
    } else {
        n = snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    }

    char tmp[PATH_MAX] = {0};
    int fd = -1;
    int error = ENAMETOOLONG;
    mode_t create_mode = exists ? 0600 : 0644;

    for (size_t i = 0; (0 < n) && ((size_t)n < sizeof(dir)) && (i < 100);
         i++) {

        unsigned count = atomic_fetch_add(&g_write_atomic_counter, 1);
        int m = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%u", path,
                         (long)getpid(), count);
        if ((0 >= m) || ((size_t)m >= sizeof(tmp))) {
            error = ENAMETOOLONG;
            break;
        }

        errno = g_test_open_error;
        if (0 == errno)
            fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                      create_mode);
        error = errno;
        if ((0 <= fd) || (EEXIST != error))
            break;
    }

    if (0 > fd) {

        // the file may be writable where its directory is not
        if (no_file_next_to(error))
            return write_in_place(path, buffer, size, "no file next to it");

        return write_atomic_failed(path, error);
    }

    struct stat st = {0};

    if (0 != fstat(fd, &st)) {
        error = errno;
        close(fd);
        unlink(tmp);
        return write_atomic_failed(path, error);
    }

    /* A file of more links is one file: a new one had the content for this
     * link only */
    if (exists && (1 < old.st_nlink)) {
        close(fd);
        unlink(tmp);
        return write_in_place(path, buffer, size, "more links to it");
    }

    errno = 0;
    bool ok = write_fd_all(fd, buffer, size) && (0 == sync_file(fd));
    error = errno;

    /* Owner first: a change of it may clear bits of the mode. Mode is
     * restored only after writing so an existing private file (e.g. 0600) is
     * never widened on disk while its temp file exists. */
    if (ok && exists &&
        ((st.st_uid != old.st_uid) || (st.st_gid != old.st_gid))) {

        if (0 != fchown(fd, old.st_uid, old.st_gid)) {
            error = errno;
            close(fd);
            unlink(tmp);
            if (!not_to_be_kept(error))
                return write_atomic_failed(path, error);
            return write_in_place(path, buffer, size,
                                  "owner or group not to be kept");
        }
    }

    /* Before the mode: until then the file is one of its owner only, and with
     * an ACL the mode of the group is its mask */
    if (ok && exists) {

        error = copy_acl(path, fd);

        if (0 != error) {
            close(fd);
            unlink(tmp);
            if (!not_to_be_kept(error))
                return write_atomic_failed(path, error);
            return write_in_place(path, buffer, size, "ACL not to be kept");
        }
    }

    if (ok && exists && (0 != fchmod(fd, old.st_mode & 07777))) {
        error = errno;
        close(fd);
        unlink(tmp);
        if (!not_to_be_kept(error))
            return write_atomic_failed(path, error);
        return write_in_place(path, buffer, size, "mode not to be kept");
    }

    if ((0 != close(fd)) && ok) {
        error = errno;
        ok = false;
    }

    if (ok && (0 != rename(tmp, path))) {
        error = errno;
        ok = false;
    }

    if (!ok) {
        unlink(tmp);
        return write_atomic_failed(path, error);
    }

    // the rename is durable with the directory only
    if (!ov_dir_sync(dir))
        ov_log_warning("WRITE, file (%s) replaced, its directory %s is not "
                       "synced",
                       path, dir);

    return OV_FILE_SUCCESS;
}

/*----------------------------------------------------------------------------*/

bool ov_file_get_16(uint16_t *out, uint8_t **rd_ptr, size_t *length,
                    ov_file_byteorder byte_order) {

    if (0 == out)
        return false;
    if (0 == rd_ptr)
        return false;
    if (0 == *rd_ptr)
        return false;
    if (0 == length)
        return false;
    if (2 > *length)
        return false;

    // *rd_ptr need not be aligned
    uint16_t read_16 = 0;
    memcpy(&read_16, *rd_ptr, sizeof(read_16));

    *rd_ptr += 2;
    *length -= 2;

    switch (byte_order) {

    case OV_FILE_RAW:

        break;

    case OV_FILE_SWAP_BYTES:
        read_16 = OV_SWAP_16(read_16);
        break;

    case OV_FILE_LITTLE_ENDIAN:

        read_16 = OV_LE16TOH(read_16);
        break;

    case OV_FILE_BIG_ENDIAN:

        read_16 = OV_BE16TOH(read_16);
        break;

    default:

        OV_ASSERT(0 && "MUST NEVER HAPPEN");
    };

    *out = read_16;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_file_get_32(uint32_t *out, uint8_t **rd_ptr, size_t *length,
                    ov_file_byteorder byte_order) {

    if (0 == out)
        return false;
    if (0 == rd_ptr)
        return false;
    if (0 == *rd_ptr)
        return false;
    if (0 == length)
        return false;
    if (4 > *length)
        return false;

    // *rd_ptr need not be aligned
    uint32_t read_32 = 0;
    memcpy(&read_32, *rd_ptr, sizeof(read_32));

    *rd_ptr += 4;
    *length -= 4;

    switch (byte_order) {

    case OV_FILE_RAW:
        break;

    case OV_FILE_SWAP_BYTES:
        read_32 = OV_SWAP_32(read_32);
        break;

    case OV_FILE_LITTLE_ENDIAN:

        read_32 = OV_LE32TOH(read_32);
        break;

    case OV_FILE_BIG_ENDIAN:

        read_32 = OV_BE32TOH(read_32);
        break;

    default:

        OV_ASSERT(0 && "MUST NEVER HAPPEN");
    };

    *out = read_32;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_file_write_16(uint8_t **write_ptr, size_t *length, uint16_t value) {

    if (0 == write_ptr || 0 == *write_ptr)
        return false;
    if (0 == length)
        return false;
    if (2 > *length)
        return false;

    // *write_ptr need not be aligned
    memcpy(*write_ptr, &value, sizeof(uint16_t));

    *write_ptr += sizeof(uint16_t);
    *length -= sizeof(uint16_t);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_file_write_32(uint8_t **write_ptr, size_t *length, uint32_t value) {

    if (0 == write_ptr || 0 == *write_ptr)
        return false;
    if (0 == length)
        return false;
    /* 4 bytes are written, so 4 are checked: else the last bytes of a
     * buffer are overrun and *length wraps to a huge number. */
    if (sizeof(uint32_t) > *length)
        return false;

    // *write_ptr need not be aligned
    memcpy(*write_ptr, &value, sizeof(uint32_t));

    *write_ptr += sizeof(uint32_t);
    *length -= sizeof(uint32_t);

    return true;
}

/*----------------------------------------------------------------------------*/
