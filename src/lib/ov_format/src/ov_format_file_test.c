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
        @file           ov_format_file_test.c

        Unit tests for the file format (ov_format_file.c): reading a file
        into memory, writing, overwriting, and all which is refused.

        All files are created in a directory of mkdtemp(), which is removed
        by the last test (and by the exit hook if a test fails).

        ------------------------------------------------------------------------
*/
#include "ov_format_file.c"

#include <dirent.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static char test_dir[PATH_MAX] = {0};

/*----------------------------------------------------------------------------*/

/* Removes the test directory and all in it (it has no directories) */
static void remove_test_dir(void) {

    if (0 == test_dir[0]) {
        return;
    }

    DIR *dir = opendir(test_dir);

    if (0 != dir) {

        struct dirent *entry = 0;

        while (0 != (entry = readdir(dir))) {

            char path[PATH_MAX] = {0};

            if ((0 == strcmp(".", entry->d_name)) ||
                (0 == strcmp("..", entry->d_name))) {
                continue;
            }

            int len =
                snprintf(path, sizeof(path), "%s/%s", test_dir, entry->d_name);

            if ((0 > len) || (sizeof(path) <= (size_t)len)) {
                continue;
            }

            chmod(path, S_IRWXU);
            unlink(path);
        }

        closedir(dir);
    }

    rmdir(test_dir);
    test_dir[0] = 0;
}

/*----------------------------------------------------------------------------*/

typedef struct {
    char path[PATH_MAX];
} test_path;

static test_path path_of(char const *name) {

    test_path p = {0};

    int len = snprintf(p.path, sizeof(p.path), "%s/%s", test_dir, name);

    if ((0 > len) || (sizeof(p.path) <= (size_t)len)) {
        p.path[0] = 0;
    }

    return p;
}

/*----------------------------------------------------------------------------*/

static bool create_file(char const *path, void const *content, size_t octets) {

    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, S_IRUSR | S_IWUSR);

    if (0 > fd) {
        return false;
    }

    bool ok = true;

    if (0 < octets) {
        ok = ((ssize_t)octets == write(fd, content, octets));
    }

    return (0 == close(fd)) && ok;
}

/*----------------------------------------------------------------------------*/

/* Whether the file holds exactly these octets */
static bool file_content_is(char const *path, void const *content,
                            size_t octets) {

    struct stat statbuf = {0};

    if ((0 != stat(path, &statbuf)) || ((off_t)octets != statbuf.st_size)) {
        return false;
    }

    int fd = open(path, O_RDONLY);

    if (0 > fd) {
        return false;
    }

    uint8_t *read_back = malloc(octets + 1);
    size_t have = 0;
    bool ok = (0 != read_back);

    while (ok && (have < octets)) {

        ssize_t result = read(fd, read_back + have, octets - have);

        if (0 >= result) {
            ok = false;
        } else {
            have += (size_t)result;
        }
    }

    ok = ok && (0 == memcmp(read_back, content, octets));

    free(read_back);
    close(fd);

    return ok;
}

/*----------------------------------------------------------------------------*/

static off_t file_size(char const *path) {

    struct stat statbuf = {0};

    if (0 != stat(path, &statbuf)) {
        return -1;
    }

    return statbuf.st_size;
}

/*----------------------------------------------------------------------------*/

/* The descriptor the next open() gets: it differs if one is leaked */
static int next_fd(void) {

    int fd = dup(STDERR_FILENO);

    if (-1 < fd) {
        close(fd);
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static bool fd_is_open(int fd) { return -1 != fcntl(fd, F_GETFD); }

/*----------------------------------------------------------------------------*/

static uint8_t *pattern(size_t octets) {

    uint8_t *data = malloc(octets + 1);

    for (size_t i = 0; (0 != data) && (i < octets); ++i) {
        data[i] = (uint8_t)((i * 31 + (i >> 8)) & 0xff);
    }

    return data;
}

/*----------------------------------------------------------------------------*/

static ssize_t write_str(ov_format *f, char const *str) {

    ov_buffer chunk = {.start = (uint8_t *)str, .length = strlen(str)};
    return ov_format_payload_write_chunk(f, &chunk);
}

/*----------------------------------------------------------------------------*/

static bool nocopy_is(ov_format *f, size_t requested, char const *expected) {

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, requested);

    if (0 == expected) {
        return (0 == buf.start) && (0 == buf.length);
    }

    return (0 != buf.start) && (strlen(expected) == buf.length) &&
           (0 == memcmp(expected, buf.start, buf.length));
}

/*----------------------------------------------------------------------------*/

static int set_up(void) {

    char template[] = "/tmp/ov_format_file_test.XXXXXX";

    testrun(0 != mkdtemp(template));
    testrun(strlen(template) < sizeof(test_dir));

    strcpy(test_dir, template);
    ov_test_set_exit_hook(remove_test_dir);

    /* Whatever the log opens when it is used first is open before the
     * tests count descriptors */
    testrun(0 == ov_format_open(0, OV_READ));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read_file_unsafe(void) {

    size_t octets = 4711;
    int fd_before = next_fd();

    // no such file
    test_path missing = path_of("read_missing");
    testrun(0 == read_file_unsafe(missing.path, &octets));
    testrun(4711 == octets);

    // an empty file has content of 0 octets, but memory
    test_path empty = path_of("read_empty");
    testrun(create_file(empty.path, 0, 0));

    uint8_t *content = read_file_unsafe(empty.path, &octets);
    testrun(0 != content);
    testrun(0 == octets);
    free(content);

    // sizes around what is read with one read()
    size_t const sizes[] = {1, 2, 4095, 4096, 4097, 65536, 1024 * 1024 + 3};

    test_path sized = path_of("read_sized");

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {

        uint8_t *expected = pattern(sizes[i]);
        testrun(0 != expected);
        testrun(create_file(sized.path, expected, sizes[i]));

        octets = 0;
        content = read_file_unsafe(sized.path, &octets);

        testrun(0 != content);
        testrun(sizes[i] == octets);
        testrun(0 == memcmp(expected, content, octets));

        free(content);
        free(expected);
    }

    testrun(0 == unlink(sized.path));

    // a symbolic link is followed
    test_path target = path_of("read_target");
    test_path link = path_of("read_link");

    testrun(create_file(target.path, "target", 6));
    testrun(0 == symlink(target.path, link.path));

    octets = 0;
    content = read_file_unsafe(link.path, &octets);
    testrun(0 != content);
    testrun(6 == octets);
    testrun(0 == memcmp("target", content, 6));
    free(content);

    // a link to nothing
    testrun(0 == unlink(target.path));
    octets = 4711;
    testrun(0 == read_file_unsafe(link.path, &octets));
    testrun(4711 == octets);
    testrun(0 == unlink(link.path));

    // a directory is no regular file
    testrun(0 == read_file_unsafe(test_dir, &octets));
    testrun(4711 == octets);

    /* A FIFO without a writer: opening it must not block, and it is
     * refused */
    test_path fifo = path_of("read_fifo");
    testrun(0 == mkfifo(fifo.path, S_IRUSR | S_IWUSR));
    testrun(0 == read_file_unsafe(fifo.path, &octets));
    testrun(4711 == octets);
    testrun(0 == unlink(fifo.path));

    // a file which must not be read (root may read anything)
    if (0 != geteuid()) {

        test_path secret = path_of("read_secret");
        testrun(create_file(secret.path, "secret", 6));
        testrun(0 == chmod(secret.path, 0));
        testrun(0 == read_file_unsafe(secret.path, &octets));
        testrun(4711 == octets);
        testrun(0 == unlink(secret.path));
    }

    testrun(0 == unlink(empty.path));

    // no descriptor stayed open, neither for what was read nor for what was
    // refused
    testrun(fd_before == next_fd());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_all(void) {

    test_path file = path_of("write_all");

    int fd = open(file.path, O_CREAT | O_RDWR | O_TRUNC, S_IRUSR | S_IWUSR);
    testrun(-1 < fd);

    ov_buffer abc = {.start = (uint8_t *)"abc", .length = 3};
    ov_buffer defgh = {.start = (uint8_t *)"defgh", .length = 5};
    ov_buffer nothing = {.start = (uint8_t *)"", .length = 0};

    // at the current position
    testrun(3 == write_all(fd, &abc, -1));
    testrun(5 == write_all(fd, &defgh, -1));
    testrun(file_content_is(file.path, "abcdefgh", 8));
    testrun(8 == lseek(fd, 0, SEEK_CUR));

    // nothing to write is no error, and writes nothing
    testrun(0 == write_all(fd, &nothing, -1));
    testrun(0 == write_all(fd, &nothing, 2));
    testrun(file_content_is(file.path, "abcdefgh", 8));

    // at an offset: the position the next append writes at stays
    testrun(3 == write_all(fd, &abc, 0));
    testrun(3 == write_all(fd, &abc, 5));
    testrun(file_content_is(file.path, "abcdeabc", 8));
    testrun(8 == lseek(fd, 0, SEEK_CUR));

    testrun(3 == write_all(fd, &abc, -1));
    testrun(file_content_is(file.path, "abcdeabcabc", 11));

    // behind the end: the file grows, with 0 in between
    testrun(3 == write_all(fd, &abc, 13));
    testrun(file_content_is(file.path, "abcdeabcabc\0\0abc", 16));
    testrun(11 == lseek(fd, 0, SEEK_CUR));

    // more than a write() can report is refused, nothing is written
    ov_buffer too_large = {.start = (uint8_t *)"abc",
                           .length = (size_t)SSIZE_MAX + 1};

    testrun(-1 == write_all(fd, &too_large, -1));
    testrun(-1 == write_all(fd, &too_large, 0));
    testrun(16 == file_size(file.path));
    testrun(11 == lseek(fd, 0, SEEK_CUR));

    testrun(0 == close(fd));

    // a descriptor which cannot be written to
    fd = open(file.path, O_RDONLY);
    testrun(-1 < fd);

    testrun(-1 == write_all(fd, &abc, -1));
    testrun(-1 == write_all(fd, &abc, 0));
    testrun(0 == write_all(fd, &nothing, -1));
    testrun(file_content_is(file.path, "abcdeabcabc\0\0abc", 16));

    testrun(0 == close(fd));
    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_is_file_and_file_data(void) {

    testrun(0 == is_file(0));
    testrun(0 == get_file_data(0));
    testrun(0 == as_file_data(0));

    int marker = 0;
    testrun((file_data *)&marker == as_file_data(&marker));

    // a memory format is no file
    uint8_t memory[8] = {0};
    ov_format *mem = ov_format_from_memory(memory, sizeof(memory), OV_READ);
    testrun(0 != mem);

    testrun(0 == is_file(mem));
    testrun(0 == get_file_data(mem));
    testrun(!file_has_more_data(0));

    // ... and nothing is read from it as a file
    ov_buffer chunk = file_read_next_payload_chunk(mem, 4, 0);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    chunk = file_read_next_payload_chunk(0, 4, 0);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    // the memory format was not read from
    testrun(sizeof(memory) ==
            ov_format_payload_read_chunk_nocopy(mem, 0).length);

    mem = ov_format_close(mem);

    test_path file = path_of("is_file");
    testrun(create_file(file.path, "content", 7));

    ov_format *f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);

    testrun(FILE_TYPE == f->type);
    testrun(0 == strcmp("file", f->type));
    testrun(OV_READ == f->mode);
    testrun(OV_READ == ov_format_get_mode(f));

    testrun((internal *)f == is_file(f));

    file_data *data = get_file_data(f);
    testrun(0 != data);
    testrun(data == ov_format_get_custom_data(f));

    // read into memory: no descriptor is kept
    testrun(-1 == data->filedescriptor);
    testrun(0 != data->mem.start);
    testrun(7 == data->mem.size);
    testrun(data->mem.start == data->mem.access_pointer);
    testrun(0 == memcmp("content", data->mem.start, 7));

    // a bare format is its own lower layer, and found by its type
    testrun(f == ((internal *)f)->lower_layer);
    testrun(f == ov_format_get(f, "file"));
    testrun(0 == ov_format_get(f, "mem"));

    f = ov_format_close(f);
    testrun(0 == f);

    f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);

    testrun(FILE_TYPE == f->type);
    testrun(OV_WRITE == f->mode);

    data = get_file_data(f);
    testrun(0 != data);
    testrun(-1 < data->filedescriptor);
    testrun(0 == data->mem.start);
    testrun(0 == data->mem.size);
    testrun(0 == data->mem.access_pointer);

    f = ov_format_close(f);
    testrun(0 == f);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_open_arguments(void) {

    test_path file = path_of("open_arguments");
    testrun(create_file(file.path, "content", 7));

    int fd_before = next_fd();

    testrun(0 == ov_format_open(0, OV_READ));
    testrun(0 == ov_format_open(0, OV_WRITE));
    testrun(0 == ov_format_open(0, OV_INVALID));

    // modes which are none
    testrun(0 == ov_format_open(file.path, OV_INVALID));
    testrun(0 == ov_format_open(file.path, (ov_format_mode)0));
    testrun(0 == ov_format_open(file.path, (ov_format_mode)3));

    // ... and the file is neither truncated nor kept open for them
    testrun(file_content_is(file.path, "content", 7));
    testrun(fd_before == next_fd());

    // an empty path
    testrun(0 == ov_format_open("", OV_READ));
    testrun(0 == ov_format_open("", OV_WRITE));

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_read(void) {

    test_path file = path_of("open_read");
    testrun(create_file(file.path, "0123456789", 10));

    ov_format *f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);

    testrun(ov_format_has_more_data(f));

    // as many as requested
    testrun(nocopy_is(f, 1, "0"));
    testrun(nocopy_is(f, 3, "123"));
    testrun(ov_format_has_more_data(f));

    // a copy
    ov_buffer *copy = ov_format_payload_read_chunk(f, 2);
    testrun(0 != copy);
    testrun(2 == copy->length);
    testrun(0 == memcmp("45", copy->start, 2));

    file_data *data = get_file_data(f);
    testrun(copy->start != data->mem.start + 4);
    copy = ov_buffer_free(copy);

    // more than there is: what is left
    testrun(nocopy_is(f, 5, "6789"));
    testrun(!ov_format_has_more_data(f));

    // the end: nothing, again and again
    testrun(nocopy_is(f, 1, 0));
    testrun(nocopy_is(f, 0, 0));
    testrun(0 == ov_format_payload_read_chunk(f, 1));
    testrun(0 == ov_format_payload_read_chunk(f, 0));
    testrun(!ov_format_has_more_data(f));

    // not to be written to
    testrun(-1 == write_str(f, "x"));

    ov_buffer x = {.start = (uint8_t *)"x", .length = 1};
    testrun(-1 == ov_format_payload_overwrite(f, 0, &x));
    testrun(-1 == file_write_payload_chunk(f, &x, data));
    testrun(-1 == file_overwrite(f, 0, &x, data));

    // no memory to get, no end to track: for writing only
    testrun(0 == ov_format_get_memory(f).start);

    uint8_t *tracker = 0;
    testrun(!ov_format_attach_end_ptr_tracker(f, &tracker));
    testrun(0 == tracker);

    f = ov_format_close(f);
    testrun(0 == f);

    testrun(file_content_is(file.path, "0123456789", 10));

    // 0 octets requested: all there is
    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 0, "0123456789"));
    testrun(!ov_format_has_more_data(f));
    testrun(nocopy_is(f, 0, 0));
    f = ov_format_close(f);

    // exactly as many as there are
    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 10, "0123456789"));
    testrun(!ov_format_has_more_data(f));
    f = ov_format_close(f);

    // one less, one more
    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 9, "012345678"));
    testrun(ov_format_has_more_data(f));
    testrun(nocopy_is(f, 2, "9"));
    testrun(!ov_format_has_more_data(f));
    f = ov_format_close(f);

    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 11, "0123456789"));
    f = ov_format_close(f);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_read_empty_file(void) {

    test_path file = path_of("open_read_empty");
    testrun(create_file(file.path, 0, 0));

    // an empty file is an empty format, no error
    ov_format *f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);

    file_data *data = get_file_data(f);
    testrun(0 != data);
    testrun(0 != data->mem.start);
    testrun(0 == data->mem.size);

    testrun(!ov_format_has_more_data(f));
    testrun(nocopy_is(f, 0, 0));
    testrun(nocopy_is(f, 1, 0));
    testrun(0 == ov_format_payload_read_chunk(f, 0));
    testrun(0 == ov_format_payload_read_chunk(f, 16));
    testrun(!ov_format_has_more_data(f));

    f = ov_format_close(f);
    testrun(0 == f);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_read_is_snapshot(void) {

    /* The file is read when it is opened: whoever truncates, overwrites or
     * removes it afterwards does not change what is read (a mapped file
     * killed the process) */

    size_t const octets = 3 * 4096 + 17;
    uint8_t *expected = pattern(octets);
    testrun(0 != expected);

    test_path file = path_of("open_read_snapshot");
    testrun(create_file(file.path, expected, octets));

    ov_format *f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);

    ov_buffer first = ov_format_payload_read_chunk_nocopy(f, 4096);
    testrun(4096 == first.length);
    testrun(0 == memcmp(expected, first.start, 4096));

    testrun(0 == truncate(file.path, 10));
    testrun(10 == file_size(file.path));

    ov_buffer second = ov_format_payload_read_chunk_nocopy(f, 4096);
    testrun(4096 == second.length);
    testrun(0 == memcmp(expected + 4096, second.start, 4096));

    // one chunk behind the other, in the memory of the format
    testrun(first.start + 4096 == second.start);

    testrun(create_file(file.path, "something else", 14));
    testrun(0 == unlink(file.path));

    ov_buffer rest = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun(octets - 2 * 4096 == rest.length);
    testrun(0 == memcmp(expected + 2 * 4096, rest.start, rest.length));

    // what was read without a copy is valid until the format is closed
    testrun(0 == memcmp(expected, first.start, 4096));
    testrun(0 == memcmp(expected + 4096, second.start, 4096));

    testrun(!ov_format_has_more_data(f));

    f = ov_format_close(f);
    free(expected);

    /* Truncated before it is opened: what is there is the content */

    testrun(create_file(file.path, "0123456789", 10));
    testrun(0 == truncate(file.path, 4));

    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 0, "0123"));
    testrun(nocopy_is(f, 0, 0));
    f = ov_format_close(f);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_read_refused(void) {

    int fd_before = next_fd();

    test_path missing = path_of("open_read_missing");
    testrun(0 == ov_format_open(missing.path, OV_READ));

    // looking for a file does not create it
    testrun(-1 == file_size(missing.path));

    // within a file
    test_path file = path_of("open_read_refused");
    test_path within = path_of("open_read_refused/file");
    testrun(create_file(file.path, "content", 7));
    testrun(0 == ov_format_open(within.path, OV_READ));

    // a directory
    testrun(0 == ov_format_open(test_dir, OV_READ));

    // a FIFO nobody writes to: must not block
    test_path fifo = path_of("open_read_fifo");
    testrun(0 == mkfifo(fifo.path, S_IRUSR | S_IWUSR));
    testrun(0 == ov_format_open(fifo.path, OV_READ));
    testrun(0 == unlink(fifo.path));

    // a link to nothing
    test_path link = path_of("open_read_link");
    testrun(0 == symlink(missing.path, link.path));
    testrun(0 == ov_format_open(link.path, OV_READ));
    testrun(0 == unlink(link.path));

    // no permission to read (root has any)
    if (0 != geteuid()) {

        testrun(0 == chmod(file.path, S_IWUSR));
        testrun(0 == ov_format_open(file.path, OV_READ));
        testrun(0 == chmod(file.path, S_IRUSR | S_IWUSR));
    }

    // nothing of it kept a descriptor open
    testrun(fd_before == next_fd());

    // a file which may be read only is read
    testrun(0 == chmod(file.path, S_IRUSR));

    ov_format *f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 0, "content"));
    f = ov_format_close(f);

    testrun(fd_before == next_fd());

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_write(void) {

    test_path file = path_of("open_write");

    mode_t mask = umask(0);

    ov_format *f = ov_format_open(file.path, OV_WRITE);

    umask(mask);

    testrun(0 != f);

    // created at once, empty, rw-r-----
    struct stat statbuf = {0};
    testrun(0 == stat(file.path, &statbuf));
    testrun(S_ISREG(statbuf.st_mode));
    testrun(0 == statbuf.st_size);
    testrun((S_IRUSR | S_IWUSR | S_IRGRP) ==
            (statbuf.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)));

    // nothing to read from it
    testrun(!ov_format_has_more_data(f));
    testrun(0 == ov_format_payload_read_chunk(f, 0));
    testrun(nocopy_is(f, 0, 0));

    // each chunk is in the file when it was written
    testrun(5 == write_str(f, "first"));
    testrun(file_content_is(file.path, "first", 5));

    testrun(7 == write_str(f, " second"));
    testrun(file_content_is(file.path, "first second", 12));

    // a chunk without content
    testrun(0 == write_str(f, ""));
    testrun(file_content_is(file.path, "first second", 12));

    // no chunk, no content
    testrun(-1 == ov_format_payload_write_chunk(f, 0));

    ov_buffer no_start = {.start = 0, .length = 3};
    testrun(-1 == ov_format_payload_write_chunk(f, &no_start));
    testrun(-1 == file_write_payload_chunk(f, &no_start, get_file_data(f)));
    testrun(-1 == file_write_payload_chunk(f, 0, get_file_data(f)));
    testrun(file_content_is(file.path, "first second", 12));

    // octets of any value
    uint8_t const binary[] = {0x00, 0xff, 0x0a, 0x00, 0x80};
    ov_buffer binary_chunk = {.start = (uint8_t *)binary,
                              .length = sizeof(binary)};

    testrun(5 == ov_format_payload_write_chunk(f, &binary_chunk));
    testrun(file_content_is(file.path, "first second\x00\xff\x0a\x00\x80", 17));

    // a file has no memory to get
    testrun(0 == ov_format_get_memory(f).start);
    testrun(0 == ov_format_get_memory(f).length);

    uint8_t *tracker = 0;
    testrun(!ov_format_attach_end_ptr_tracker(f, &tracker));
    testrun(0 == tracker);

    // closed: the descriptor is, the content stays
    int fd = get_file_data(f)->filedescriptor;
    testrun(fd_is_open(fd));

    f = ov_format_close(f);
    testrun(0 == f);

    testrun(!fd_is_open(fd));
    testrun(file_content_is(file.path, "first second\x00\xff\x0a\x00\x80", 17));

    // a file which exists is truncated, permissions within 0640 stay
    testrun(0 == chmod(file.path, S_IRUSR | S_IWUSR));

    f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);

    testrun(0 == file_size(file.path));
    testrun(0 == stat(file.path, &statbuf));
    testrun((S_IRUSR | S_IWUSR) ==
            (statbuf.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)));

    testrun(3 == write_str(f, "new"));
    f = ov_format_close(f);
    testrun(file_content_is(file.path, "new", 3));

    // an existing file with more permissions loses them, none are added
    testrun(0 == chmod(file.path, S_IRWXU | S_IRWXG | S_IRWXO));

    f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);
    f = ov_format_close(f);

    testrun(0 == stat(file.path, &statbuf));
    testrun((S_IRUSR | S_IWUSR | S_IRGRP) ==
            (statbuf.st_mode & 07777));

    testrun(0 == chmod(file.path, S_IWUSR | S_IRUSR | S_IWOTH));

    f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);
    f = ov_format_close(f);

    testrun(0 == stat(file.path, &statbuf));
    testrun((S_IRUSR | S_IWUSR) == (statbuf.st_mode & 07777));

    // opened and closed without a write: empty
    f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);
    f = ov_format_close(f);
    testrun(0 == file_size(file.path));

    // a symbolic link is refused on write (O_NOFOLLOW)
    test_path link = path_of("open_write_link");
    testrun(0 == symlink(file.path, link.path));

    testrun(0 == ov_format_open(link.path, OV_WRITE));

    testrun(0 == lstat(link.path, &statbuf));
    testrun(S_ISLNK(statbuf.st_mode));

    testrun(0 == unlink(link.path));
    testrun(0 == unlink(file.path));

    // a FIFO without a reader: must not block and must be refused on write
    test_path fifo = path_of("open_write_fifo");
    testrun(0 == mkfifo(fifo.path, S_IRUSR | S_IWUSR));
    testrun(0 == ov_format_open(fifo.path, OV_WRITE));
    testrun(0 == unlink(fifo.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_write_refused(void) {

    int fd_before = next_fd();

    // a directory which is not there
    test_path nowhere = path_of("no_such_dir/file");
    testrun(0 == ov_format_open(nowhere.path, OV_WRITE));
    testrun(-1 == file_size(nowhere.path));

    // a directory
    testrun(0 == ov_format_open(test_dir, OV_WRITE));

    // within a file
    test_path file = path_of("open_write_refused");
    test_path within = path_of("open_write_refused/file");
    testrun(create_file(file.path, "content", 7));
    testrun(0 == ov_format_open(within.path, OV_WRITE));

    // a path longer than a path may be
    char too_long[2 * PATH_MAX] = {0};
    memset(too_long, 'a', sizeof(too_long) - 1);
    too_long[0] = '/';
    testrun(0 == ov_format_open(too_long, OV_WRITE));
    testrun(0 == ov_format_open(too_long, OV_READ));

    // root writes whatever the permissions are
    if (0 != geteuid()) {

        // a file which is read only: refused and not truncated
        testrun(0 == chmod(file.path, S_IRUSR));
        testrun(0 == ov_format_open(file.path, OV_WRITE));
        testrun(file_content_is(file.path, "content", 7));
        testrun(0 == chmod(file.path, S_IRUSR | S_IWUSR));

        // a directory which is read only: no file is created
        test_path created = path_of("open_write_created");

        testrun(0 == chmod(test_dir, S_IRUSR | S_IXUSR));
        ov_format *f = ov_format_open(created.path, OV_WRITE);
        testrun(0 == chmod(test_dir, S_IRWXU));

        testrun(0 == f);
        testrun(-1 == file_size(created.path));
    }

    testrun(file_content_is(file.path, "content", 7));
    testrun(fd_before == next_fd());

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_file_write_payload_chunk(void) {

    test_path file = path_of("write_payload_chunk");

    ov_format *f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);

    file_data *data = get_file_data(f);
    testrun(0 != data);

    ov_buffer abc = {.start = (uint8_t *)"abc", .length = 3};

    testrun(3 == file_write_payload_chunk(f, &abc, data));
    testrun(file_content_is(file.path, "abc", 3));

    // no data of a file
    testrun(-1 == file_write_payload_chunk(f, &abc, 0));

    // data without a descriptor
    file_data no_fd = {.filedescriptor = -1};
    testrun(-1 == file_write_payload_chunk(f, &abc, &no_fd));

    testrun(file_content_is(file.path, "abc", 3));

    // a format which reads is not written to, even with a descriptor
    ov_format *reading = ov_format_open(file.path, OV_READ);
    testrun(0 != reading);

    testrun(-1 == file_write_payload_chunk(reading, &abc, data));
    testrun(-1 == file_overwrite(reading, 0, &abc, data));
    testrun(file_content_is(file.path, "abc", 3));

    reading = ov_format_close(reading);

    /* A descriptor which is not written to any more: an error, not
     * "0 octets written" */

    int fd = data->filedescriptor;
    int read_only = open(file.path, O_RDONLY);
    testrun(-1 < read_only);

    data->filedescriptor = read_only;
    testrun(-1 == file_write_payload_chunk(f, &abc, data));
    testrun(-1 == file_overwrite(f, 0, &abc, data));
    data->filedescriptor = fd;

    testrun(0 == close(read_only));

    testrun(3 == file_write_payload_chunk(f, &abc, data));
    testrun(file_content_is(file.path, "abcabc", 6));

    f = ov_format_close(f);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_overwrite_on_fd_nocheck(void) {

    test_path file = path_of("overwrite_on_fd");
    testrun(create_file(file.path, "0123456789", 10));

    int fd = open(file.path, O_RDWR);
    testrun(-1 < fd);

    ov_buffer abc = {.start = (uint8_t *)"abc", .length = 3};
    ov_buffer nothing = {.start = (uint8_t *)"", .length = 0};
    ov_buffer all = {.start = (uint8_t *)"ABCDEFGHIJ", .length = 10};
    ov_buffer more = {.start = (uint8_t *)"ABCDEFGHIJK", .length = 11};

    // at the start, in the middle
    testrun(3 == overwrite_on_fd_nocheck(fd, 0, &abc));
    testrun(file_content_is(file.path, "abc3456789", 10));

    testrun(3 == overwrite_on_fd_nocheck(fd, 4, &abc));
    testrun(file_content_is(file.path, "abc3abc789", 10));

    // up to the last octet
    testrun(3 == overwrite_on_fd_nocheck(fd, 7, &abc));
    testrun(file_content_is(file.path, "abc3abcabc", 10));

    // one octet behind the end: refused as a whole, nothing is written
    testrun(-1 == overwrite_on_fd_nocheck(fd, 8, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, 9, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, 10, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, 11, &abc));
    testrun(file_content_is(file.path, "abc3abcabc", 10));

    // offsets which wrap when the length is added
    testrun(-1 == overwrite_on_fd_nocheck(fd, SIZE_MAX, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, SIZE_MAX - 2, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, SIZE_MAX - 3, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, (size_t)SSIZE_MAX, &abc));
    testrun(-1 == overwrite_on_fd_nocheck(fd, (size_t)SSIZE_MAX + 1, &abc));
    testrun(file_content_is(file.path, "abc3abcabc", 10));

    // nothing: fine up to the end, not behind it
    testrun(0 == overwrite_on_fd_nocheck(fd, 0, &nothing));
    testrun(0 == overwrite_on_fd_nocheck(fd, 10, &nothing));
    testrun(-1 == overwrite_on_fd_nocheck(fd, 11, &nothing));
    testrun(file_content_is(file.path, "abc3abcabc", 10));

    // all of it, and one more than all of it
    testrun(10 == overwrite_on_fd_nocheck(fd, 0, &all));
    testrun(file_content_is(file.path, "ABCDEFGHIJ", 10));
    testrun(-1 == overwrite_on_fd_nocheck(fd, 0, &more));
    testrun(file_content_is(file.path, "ABCDEFGHIJ", 10));

    // the position of the descriptor was not moved
    testrun(0 == lseek(fd, 0, SEEK_CUR));

    testrun(0 == close(fd));

    // a descriptor which cannot be written to
    fd = open(file.path, O_RDONLY);
    testrun(-1 < fd);
    testrun(-1 == overwrite_on_fd_nocheck(fd, 0, &abc));
    testrun(file_content_is(file.path, "ABCDEFGHIJ", 10));
    testrun(0 == close(fd));

    // an empty file: nothing to overwrite
    testrun(create_file(file.path, 0, 0));

    fd = open(file.path, O_RDWR);
    testrun(-1 < fd);
    testrun(-1 == overwrite_on_fd_nocheck(fd, 0, &abc));
    testrun(0 == overwrite_on_fd_nocheck(fd, 0, &nothing));
    testrun(-1 == overwrite_on_fd_nocheck(fd, 1, &nothing));
    testrun(0 == file_size(file.path));
    testrun(0 == close(fd));

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_file_overwrite(void) {

    test_path file = path_of("file_overwrite");

    ov_format *f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);

    file_data *data = get_file_data(f);

    ov_buffer abc = {.start = (uint8_t *)"abc", .length = 3};
    ov_buffer xy = {.start = (uint8_t *)"xy", .length = 2};
    ov_buffer no_start = {.start = 0, .length = 3};

    // nothing written yet: nothing to overwrite
    testrun(-1 == ov_format_payload_overwrite(f, 0, &abc));
    testrun(0 == file_size(file.path));

    testrun(10 == write_str(f, "0123456789"));

    testrun(3 == ov_format_payload_overwrite(f, 2, &abc));
    testrun(file_content_is(file.path, "01abc56789", 10));

    // exactly up to the end, and one over
    testrun(2 == ov_format_payload_overwrite(f, 8, &xy));
    testrun(file_content_is(file.path, "01abc567xy", 10));

    testrun(-1 == ov_format_payload_overwrite(f, 9, &xy));
    testrun(-1 == ov_format_payload_overwrite(f, 10, &xy));
    testrun(-1 == ov_format_payload_overwrite(f, SIZE_MAX, &xy));
    testrun(file_content_is(file.path, "01abc567xy", 10));

    // what is written next is appended: overwriting does not move the end
    testrun(3 == write_str(f, "+++"));
    testrun(file_content_is(file.path, "01abc567xy+++", 13));

    // ... and can be overwritten then
    testrun(2 == ov_format_payload_overwrite(f, 11, &xy));
    testrun(file_content_is(file.path, "01abc567xy+xy", 13));

    testrun(3 == write_str(f, "end"));
    testrun(file_content_is(file.path, "01abc567xy+xyend", 16));

    // invalid arguments
    testrun(-1 == ov_format_payload_overwrite(0, 0, &abc));
    testrun(-1 == ov_format_payload_overwrite(f, 0, 0));
    testrun(-1 == ov_format_payload_overwrite(f, 0, &no_start));

    testrun(-1 == file_overwrite(0, 0, &abc, data));
    testrun(-1 == file_overwrite(f, 0, &abc, 0));
    testrun(-1 == file_overwrite(0, 0, &abc, 0));
    testrun(-1 == file_overwrite(f, 0, 0, data));
    testrun(-1 == file_overwrite(f, 0, &no_start, data));

    file_data no_fd = {.filedescriptor = -1};
    testrun(-1 == file_overwrite(f, 0, &abc, &no_fd));

    testrun(file_content_is(file.path, "01abc567xy+xyend", 16));

    // with valid arguments it is the same as through the format
    testrun(3 == file_overwrite(f, 13, &abc, data));
    testrun(file_content_is(file.path, "01abc567xy+xyabc", 16));

    f = ov_format_close(f);

    testrun(file_content_is(file.path, "01abc567xy+xyabc", 16));

    // read back through a format
    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);
    testrun(nocopy_is(f, 0, "01abc567xy+xyabc"));
    f = ov_format_close(f);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_file_free_data(void) {

    testrun(0 == file_free_data(0));

    test_path file = path_of("free_data");
    testrun(create_file(file.path, "content", 7));

    // content read and a descriptor: both are released
    file_data *data = calloc(1, sizeof(file_data));
    testrun(0 != data);

    data->mem.start = malloc(16);
    data->mem.size = 16;
    data->mem.access_pointer = data->mem.start;
    data->filedescriptor = open(file.path, O_RDONLY);

    int fd = data->filedescriptor;
    testrun(-1 < fd);
    testrun(fd_is_open(fd));

    testrun(0 == file_free_data(data));
    testrun(!fd_is_open(fd));

    // neither content nor descriptor (-1, not 0 which is stdin)
    data = calloc(1, sizeof(file_data));
    testrun(0 != data);
    data->filedescriptor = -1;

    bool stdin_open = fd_is_open(STDIN_FILENO);
    testrun(0 == file_free_data(data));
    testrun(stdin_open == fd_is_open(STDIN_FILENO));

    // closing a format releases the descriptor it wrote to
    int fd_before = next_fd();

    ov_format *f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);
    testrun(fd_before == get_file_data(f)->filedescriptor);
    testrun(fd_before != next_fd());

    f = ov_format_close(f);
    testrun(fd_before == next_fd());

    // ... and so does closing it without its lower layers
    f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);
    testrun(fd_before != next_fd());

    f = ov_format_close_non_recursive(f);
    testrun(0 == f);
    testrun(fd_before == next_fd());

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_read_round_trip(void) {

    /* Chunks of lengths which do not fit each other, written and read
     * back */

    size_t const octets = 1024 * 1024 + 311;
    uint8_t *expected = pattern(octets);
    testrun(0 != expected);

    test_path file = path_of("round_trip");

    ov_format *f = ov_format_open(file.path, OV_WRITE);
    testrun(0 != f);

    size_t written = 0;
    size_t chunk_octets = 1;

    while (written < octets) {

        if (chunk_octets > octets - written) {
            chunk_octets = octets - written;
        }

        ov_buffer chunk = {.start = expected + written, .length = chunk_octets};

        testrun((ssize_t)chunk_octets ==
                ov_format_payload_write_chunk(f, &chunk));

        written += chunk_octets;
        chunk_octets = chunk_octets * 3 + 1;
    }

    testrun(octets == written);

    // patch what was written
    ov_buffer patch = {.start = (uint8_t *)"PATCH", .length = 5};
    testrun(5 == ov_format_payload_overwrite(f, octets - 5, &patch));
    testrun(5 == ov_format_payload_overwrite(f, 4096 - 2, &patch));

    memcpy(expected + octets - 5, "PATCH", 5);
    memcpy(expected + 4096 - 2, "PATCH", 5);

    f = ov_format_close(f);
    testrun(0 == f);

    testrun((off_t)octets == file_size(file.path));

    f = ov_format_open(file.path, OV_READ);
    testrun(0 != f);

    size_t read_octets = 0;
    size_t requested = 7;

    while (ov_format_has_more_data(f)) {

        ov_buffer chunk = ov_format_payload_read_chunk_nocopy(f, requested);

        testrun(0 != chunk.start);
        testrun(0 < chunk.length);
        testrun(chunk.length <= requested);
        testrun(chunk.length <= octets - read_octets);

        // less than requested at the end only
        testrun((chunk.length == requested) ||
                (read_octets + chunk.length == octets));

        testrun(0 == memcmp(expected + read_octets, chunk.start, chunk.length));

        read_octets += chunk.length;
        requested = requested * 2 + 3;
    }

    testrun(octets == read_octets);
    testrun(nocopy_is(f, 0, 0));

    f = ov_format_close(f);
    free(expected);

    testrun(0 == unlink(file.path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An error of close() is the last chance to learn that something is lost. Here:
 * EBADF, the descriptor was closed before. */
static int test_close_error_is_told(void) {

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/close_error", test_dir);

    for (size_t fails = 0; fails < 2; ++fails) {

        ov_format *f = ov_format_open(path, OV_WRITE);
        testrun(0 != f);
        testrun(3 == write_str(f, "abc"));

        file_data *file = get_file_data(f);
        testrun(0 != file);

        int const fd = file->filedescriptor;
        testrun(-1 < fd);

        if (fails) {
            testrun(0 == close(fd));
        }

        bool ok = (0 != fails);
        testrun(0 == ov_format_close_checked(f, &ok));
        testrun(ok == (0 == fails));

        // closed, once
        testrun(-1 == fcntl(fd, F_GETFD));
    }

    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    // each test removed what it created: the directory is empty
    char dir[PATH_MAX] = {0};
    strcpy(dir, test_dir);

    testrun(0 == rmdir(dir));

    test_dir[0] = 0;

    struct stat statbuf = {0};
    testrun(-1 == stat(dir, &statbuf));
    testrun(ENOENT == errno);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_file", set_up, test_read_file_unsafe, test_write_all,
            test_is_file_and_file_data, test_ov_format_open_arguments,
            test_open_read, test_open_read_empty_file,
            test_open_read_is_snapshot, test_open_read_refused, test_open_write,
            test_open_write_refused, test_file_write_payload_chunk,
            test_overwrite_on_fd_nocheck, test_file_overwrite,
            test_file_free_data, test_write_read_round_trip,
            test_close_error_is_told, tear_down);

/*----------------------------------------------------------------------------*/
