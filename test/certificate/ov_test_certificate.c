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
        @file           ov_test_certificate.c

        @brief          The test certificates and keys, as files of the user
                        who runs the test.

        A private key of another user than root and the effective one is
        refused (ov_dtls_private_key_open). The ones of the checkout belong
        to who made the checkout: as root, no test with a key passed. Nor
        would a copy made by make do, if the tests are run by another user
        than the one who built them.

        So this file is linked to each test program (makefile_targets.mk,
        never to a library or a service) and copies them, before main, from
        resources/certificate to build/test/certificate, which OV_TEST_CERT,
        OV_TEST_CERT_KEY, ... name. A copy which is there already is used
        if it is one of the running user and has the same content. Else it
        is replaced by rename: a test which runs at the same time sees the
        old or the new one, both complete. (Tests run by two users at the
        same time out of one build directory are not supported.)

        Whatever fails is told, and left to the test which needs the file.

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef OV_TEST_CERT_SOURCE_DIR
#error "Must provide -D OV_TEST_CERT_SOURCE_DIR=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_DIR
#error "Must provide -D OV_TEST_CERT_DIR=value while compiling this file."
#endif

/* (behind an empty string: cppcheck takes the values of the command line
 * without their quotes, and an argument which starts with / for an error) */
#define SOURCE_DIR "" OV_TEST_CERT_SOURCE_DIR
#define COPY_DIR "" OV_TEST_CERT_DIR

#define FILE_MAX_SIZE 16384

/*----------------------------------------------------------------------------*/

/* The content of the file at path, -1 if it cannot be read or is too big */
static ssize_t read_file(const char *path, char *data, size_t size,
                         struct stat *sb) {

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (0 > fd)
        return -1;

    size_t used = 0;
    ssize_t got = -1;

    if ((0 == fstat(fd, sb)) && S_ISREG(sb->st_mode)) {

        while ((used < size) &&
               (0 < (got = read(fd, data + used, size - used))))
            used += (size_t)got;
    }

    close(fd);

    // (used == size: there may be more)
    return ((0 == got) && (used < size)) ? (ssize_t)used : -1;
}

/*----------------------------------------------------------------------------*/

static bool write_file(const char *path, const char *data, size_t size,
                       mode_t mode) {

    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                  0600);
    if (0 > fd)
        return false;

    // fchmod: whatever the umask is
    bool ok = (ssize_t)size == write(fd, data, size);
    ok = ok && (0 == fchmod(fd, mode));

    return (0 == close(fd)) && ok;
}

/*----------------------------------------------------------------------------*/

static bool copy_certificate(const char *name, mode_t mode) {

    char from[PATH_MAX] = {0};
    char to[PATH_MAX] = {0};
    char temp[PATH_MAX] = {0};

    int a = snprintf(from, sizeof(from), "%s/%s", SOURCE_DIR, name);
    int b = snprintf(to, sizeof(to), "%s/%s", COPY_DIR, name);
    int c = snprintf(temp, sizeof(temp), "%s/.%s.%ld", COPY_DIR, name,
                     (long)getpid());

    if ((0 > a) || (0 > b) || (0 > c) || ((size_t)a >= sizeof(from)) ||
        ((size_t)b >= sizeof(to)) || ((size_t)c >= sizeof(temp))) {
        errno = ENAMETOOLONG;
        return false;
    }

    char wanted[FILE_MAX_SIZE];
    char present[FILE_MAX_SIZE];
    struct stat sb = {0};

    ssize_t size = read_file(from, wanted, sizeof(wanted), &sb);
    if (0 > size)
        return false;

    ssize_t there = read_file(to, present, sizeof(present), &sb);

    if ((there == size) && (sb.st_uid == geteuid()) &&
        ((sb.st_mode & 07777) == mode) &&
        (0 == memcmp(wanted, present, (size_t)size)))
        return true;

    // left behind by a process of this id which was killed
    unlink(temp);

    if (write_file(temp, wanted, (size_t)size, mode) &&
        (0 == rename(temp, to)))
        return true;

    int err = errno;
    unlink(temp);
    errno = err;
    return false;
}

/*----------------------------------------------------------------------------*/

__attribute__((constructor)) static void copy_certificates(void) {

    static const char *const names[] = {"openvocs.test", "one", "two"};

    int err = errno;

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {

        char cert[64] = {0};
        char key[64] = {0};
        snprintf(cert, sizeof(cert), "%s.crt", names[i]);
        snprintf(key, sizeof(key), "%s.key", names[i]);

        if (!copy_certificate(cert, 0644) || !copy_certificate(key, 0600))
            fprintf(stderr, "test certificate %s not copied to %s: %s\n",
                    names[i], COPY_DIR, strerror(errno));
    }

    errno = err;
}

/*----------------------------------------------------------------------------*/
