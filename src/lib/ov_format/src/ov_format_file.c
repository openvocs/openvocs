/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/


#include "ov_format_internal.h"

/*****************************************************************************
                                  FILE Format
 ****************************************************************************/

#include <fcntl.h>
#include <limits.h>
#include <ov_arch/ov_arch_compile.h>
#include <sys/stat.h>
#include <sys/types.h>

/*----------------------------------------------------------------------------*/

/* A file is read into memory, it is not mapped: a mapped file which another
 * process truncated killed us with SIGBUS on the next read of the part
 * gone. */

static uint8_t *read_file_unsafe(char const *path, size_t *file_size) {

    int fd = -1;
    uint8_t *content = 0;

    OV_ASSERT(0 != path);
    OV_ASSERT(0 != file_size);

    /* O_NONBLOCK: to open a FIFO without a writer blocked forever. Anything
     * but a regular file is refused below anyhow. */

    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

    if (0 > fd) {
        char errbuf[128] = {0};
        ov_log_error("Could not open %s: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    struct stat statbuf = {0};

    if (0 != fstat(fd, &statbuf)) {

        char errbuf[128] = {0};
        ov_log_error("fstat failed: %s",
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    if (!S_ISREG(statbuf.st_mode)) {

        ov_log_error("%s is no regular file", path);
        goto error;
    }

    /* The whole file is read into memory: 512 MiB at most (documented in
     * ov_format.h) */
    const uintmax_t max_file_octets = OV_FORMAT_FILE_READ_MAX_OCTETS;
    if ((0 > statbuf.st_size) || ((uintmax_t)statbuf.st_size > max_file_octets)) {

        ov_log_error("%s too large", path);
        goto error;
    }

    size_t size = (size_t)statbuf.st_size;

    // an empty file is an empty format, but the memory format needs memory
    content = malloc(size + 1);

    if (0 == content) {
        ov_log_error("Could not allocate %zu octets for %s", size, path);
        goto error;
    }

    size_t octets_read = 0;

    while (octets_read < size) {

        ssize_t result = read(fd, content + octets_read, size - octets_read);

        if ((0 > result) && (EINTR == errno)) {
            continue;
        }

        if (0 > result) {
            char errbuf[128] = {0};
            ov_log_error("Could not read %s: %s", path,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            goto error;
        }

        if (0 == result) {
            // somebody truncated it meanwhile: what is there is the content
            break;
        }

        octets_read += (size_t)result;
    }

    close(fd);
    fd = -1;

    *file_size = octets_read;

    return content;

error:

    // the descriptor stayed open for each file which could not be mapped
    if (-1 < fd) {
        close(fd);
    }

    free(content);

    return 0;
}

/*----------------------------------------------------------------------------*/

/* Writes all of the chunk, at the offset if it is not negative, at the
 * current position otherwise. write() may write less than it was asked to,
 * or be interrupted: the rest is written again.
 * @return octets written: all of them, or as many as were written before an
 * error. -1 if nothing could be written. */

static ssize_t write_all(int fd, ov_buffer const *chunk, off_t offset) {

    OV_ASSERT(-1 < fd);
    OV_ASSERT(0 != chunk);

    size_t written = 0;

    if (chunk->length > SSIZE_MAX) {
        ov_log_error("Chunk too large to write");
        return -1;
    }

    while (written < chunk->length) {

        ssize_t result = 0;

        if (0 > offset) {

            result = write(fd, chunk->start + written, chunk->length - written);

        } else {

            result = pwrite(fd, chunk->start + written,
                            chunk->length - written, offset + (off_t)written);
        }

        if ((0 > result) && (EINTR == errno)) {
            continue;
        }

        if (0 >= result) {

            char errbuf[128] = {0};
            ov_log_error(
                "Could not write to file: %s",
                (0 > result) ? ov_arch_strerror(errno, errbuf, sizeof(errbuf))
                             : "nothing written");
            break;
        }

        written += (size_t)result;
    }

    if ((0 == written) && (0 < chunk->length)) {
        return -1;
    }

    return (ssize_t)written;
}

/*----------------------------------------------------------------------------*/

/* file_data is defined in ov_format_internal.h */

/*----------------------------------------------------------------------------*/

// const and internal: nobody else can change it
OV_FORMAT_INTERNAL char const *const FILE_TYPE = "file";

/*----------------------------------------------------------------------------*/

static internal *is_file(ov_format const *f) {

    if (0 == f)
        return 0;

    if (FILE_TYPE == f->type)
        return ov_format_i_internal(f);

    return 0;
}

/*----------------------------------------------------------------------------*/

static file_data *as_file_data(void *data) {

    if (0 == data)
        return data;

    return data;
}

/*----------------------------------------------------------------------------*/

static file_data *get_file_data(ov_format *f) {

    internal *iformat = is_file(f);

    if (0 == iformat) {

        ov_log_error("Expected bare format");
        goto error;
    }

    return as_file_data(iformat->data);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

static ov_buffer
file_read_next_payload_chunk(ov_format *f, size_t requested_bytes, void *data) {

    UNUSED(data);

    file_data *file = get_file_data(f);

    if (0 == file) {

        ov_log_error("Require file format");
        goto error;
    }

    /* The file was read into memory on open */
    return read_next_payload_chunk_from_mem(&file->mem, requested_bytes);

error:

    return (ov_buffer){0};
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL ssize_t file_write_payload_chunk(ov_format *f, ov_buffer const *chunk,
                                        void *data) {

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("chunk is a 0 pointer");
        goto error;
    }

    file_data *file = data;

    if (0 == file) {

        goto error;
    }

    if (f->mode != OV_WRITE) {

        ov_log_error("Format is not writable");
        goto error;
    }

    if (-1 < file->filedescriptor) {

        /* All of the chunk, not the result of one write(): what it does not
         * write would be lost, unless the caller looks at the count. */
        return write_all(file->filedescriptor, chunk, -1);
    }

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL ssize_t overwrite_on_fd_nocheck(int fd, size_t offset,
                                       ov_buffer const *chunk) {

    ssize_t bytes_written = -1;

    OV_ASSERT(-1 < fd);
    OV_ASSERT(0 != chunk);
    OV_ASSERT(0 != chunk->start);

    struct stat statbuf = {0};

    if (0 != fstat(fd, &statbuf)) {
        ov_log_error("Could not get file size");
        goto error;
    }

    OV_ASSERT(0 <= statbuf.st_size);

    if ((offset > (size_t)statbuf.st_size) ||
        (chunk->length > (size_t)statbuf.st_size - offset)) {

        ov_log_error("File not big enough - need %zu bytes at %zu, only got "
                     "%zu bytes",
                     chunk->length, offset, (size_t)statbuf.st_size);
        goto error;
    }

    /* -1 unless all was written, never the negated -1 of an error ("1
     * octet written"). All of the chunk is written, not a part of it, at
     * the offset, without moving the position the next append writes at. */

    ssize_t result = write_all(fd, chunk, (off_t)offset);

    if (result != (ssize_t)chunk->length) {

        ov_log_error("Could not overwrite %zu octets at %zu: %zd written",
                     chunk->length, offset, result);
        goto error;
    }

    bytes_written = result;

error:

    return bytes_written;
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL ssize_t file_overwrite(ov_format *f, size_t offset,
                              ov_buffer const *chunk, void *data) {

    file_data *fdata = data;

    if (0 == fdata) {

        goto error;
    }

    if (0 == f) {
        ov_log_error("No format to write to given");
        goto error;
    }

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("No chunk to write given");
        goto error;
    }

    if (f->mode != OV_WRITE) {

        ov_log_error("Format is not writable");
        goto error;
    }

    if (-1 < fdata->filedescriptor) {

        return overwrite_on_fd_nocheck(fdata->filedescriptor, offset, chunk);
    }

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static void *file_free_data(void *data) {

    file_data *file = as_file_data(data);

    if (0 == file)
        return data;

    // the content read, 0 for writing
    free(file->mem.start);
    file->mem.start = 0;
    file->mem.size = 0;

    if (-1 < file->filedescriptor) {

        close(file->filedescriptor);
        file->filedescriptor = -1;
    }

    memset(file, 0, sizeof(*file));

    file = ov_free(file);

    return file;
}

/*----------------------------------------------------------------------------*/

/* The file is closed here, not with its data: the file system may tell only now
 * that something written before is lost (NFS, a quota). The descriptor is gone
 * in any case, also with an error. */
static bool file_close_data(void *data) {

    file_data *file = as_file_data(data);

    if ((0 == file) || (0 > file->filedescriptor)) {
        return true;
    }

    int const fd = file->filedescriptor;
    file->filedescriptor = -1;

    if (0 == close(fd)) {
        return true;
    }

    char errbuf[128] = {0};
    ov_log_error("Could not close a file, what was written may be lost: %s",
                 ov_arch_strerror(errno, errbuf, sizeof(errbuf)));

    return false;
}

/*----------------------------------------------------------------------------*/

static bool file_has_more_data(ov_format const *f) {

    file_data *file = as_file_data(ov_format_get_custom_data(f));

    if (0 == file)
        goto error;

    return file->mem.access_pointer < file->mem.start + file->mem.size;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_format *open_file_read(char const *path) {

    size_t length_bytes = 0;

    uint8_t *content = read_file_unsafe(path, &length_bytes);

    if (0 == content) {

        ov_log_error("Could not open file %s", path);
        goto error;
    }

    internal *f = calloc(1, sizeof(internal));
    file_data *file = calloc(1, sizeof(file_data));

    if ((0 == f) || (0 == file)) {
        f = ov_free(f);
        file = ov_free(file);
        free(content);
        goto error;
    }

    f->magic_bytes = OV_FORMAT_INTERNAL_MAGIC_BYTES;
    f->data = file;

    file->mem.start = content;
    file->mem.size = length_bytes;
    file->mem.access_pointer = content;
    file->filedescriptor = -1;

    f->public = (ov_format){

        .type = FILE_TYPE,
        .mode = OV_READ,

    };

    f->free_data = file_free_data;
    f->read_next_payload_chunk = file_read_next_payload_chunk;
    f->write_payload_chunk = 0;
    f->has_more_data = file_has_more_data;

    f->lower_layer = &f->public;

    return ov_format_i_publish(f);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

static ov_format *open_file_write(char const *path) {

    /* rw-r-----: data, not executable.
     * O_NONBLOCK | O_NOFOLLOW + fstat(S_ISREG) refuse symlinks and special
     * files (such as FIFOs that would block open()). */

    int fd = open(path,
                  O_CREAT | O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW,
                  S_IRUSR | S_IWUSR | S_IRGRP);

    if (0 > fd) {

        char errbuf[128] = {0};
        ov_log_error("Could not open %s for writing: %s (%i)", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)), errno);
        goto error;
    }

    struct stat statbuf = {0};

    if ((0 != fstat(fd, &statbuf)) || !S_ISREG(statbuf.st_mode)) {

        ov_log_error("%s is no regular file", path);
        close(fd);
        goto error;
    }

    /* The mode of open() is for new files only: an existing file keeps
     * its mode. Bits beyond rw-r----- are taken away, none added. Only the
     * owner may change the mode: a file of another user is written as it
     * is, with a warning. */
    mode_t const allowed = S_IRUSR | S_IWUSR | S_IRGRP;
    mode_t const current = statbuf.st_mode & 07777;

    if ((0 != (current & ~allowed)) &&
        (0 != fchmod(fd, current & allowed))) {

        char errbuf[128] = {0};
        ov_log_warning("Could not restrict the mode of %s to 0640: %s (%i)",
                       path, ov_arch_strerror(errno, errbuf, sizeof(errbuf)),
                       errno);
    }

    if (0 != ftruncate(fd, 0)) {

        char errbuf[128] = {0};
        ov_log_error("Could not truncate %s: %s (%i)", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)), errno);
        close(fd);
        goto error;
    }

    internal *f = calloc(1, sizeof(internal));
    file_data *file = calloc(1, sizeof(file_data));

    if ((0 == f) || (0 == file)) {
        f = ov_free(f);
        file = ov_free(file);
        close(fd);
        goto error;
    }

    f->magic_bytes = OV_FORMAT_INTERNAL_MAGIC_BYTES;
    f->data = file;

    file->mem.start = 0;
    file->mem.size = 0;
    file->mem.access_pointer = 0;
    file->filedescriptor = fd;

    f->public = (ov_format){

        .type = FILE_TYPE,
        .mode = OV_WRITE,

    };

    f->free_data = file_free_data;
    f->read_next_payload_chunk = 0;
    f->write_payload_chunk = file_write_payload_chunk;
    f->overwrite = file_overwrite;
    f->close_data = file_close_data;
    f->has_more_data = 0;

    f->lower_layer = &f->public;

    return ov_format_i_publish(f);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_open(char const *path, ov_format_mode mode) {

    if (0 == path) {

        ov_log_error("No file path given");
        goto error;
    }

    if (OV_READ == mode) {

        return open_file_read(path);
    }

    if (OV_WRITE == mode) {

        return open_file_write(path);
    }

error:

    return 0;
}

