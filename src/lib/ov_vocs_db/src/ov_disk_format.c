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
        @file           ov_disk_format.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_disk_format.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>
#include <ov_base/ov_version.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* More than any version writes */
#define FORMAT_MAX_BYTES 4096

#define KEY_FORMAT "format"
#define KEY_MINOR "minor"
#define KEY_WRITTEN_BY "written_by"

typedef enum {

    FORMAT_READ = 0,
    FORMAT_MISSING,
    FORMAT_DAMAGED,
    FORMAT_UNREADABLE // errno tells why

} format_result;

typedef struct {

    uint64_t major;
    uint64_t minor;
    char written_by[64]; // printable ASCII, for the log

} Format;

/*----------------------------------------------------------------------------*/

static void copy_printable(char *out, size_t size, const char *str) {

    size_t i = 0;

    for (; str && str[i] && (i + 1 < size); i++)
        out[i] = ((0x20 < str[i]) && (0x7f > str[i])) ? str[i] : '_';

    out[i] = 0;
}

/*----------------------------------------------------------------------------*/

static bool format_from_json(const char *json, size_t size, Format *out) {

    ov_value *value =
        ov_value_json_parse(json, size, ov_value_config_default(), NULL);
    const ov_value *minor = ov_value_object_get(value, KEY_MINOR);

    *out = (Format){0};

    // (whatever else is within is of a later version, and ignored)
    const bool ok =
        ov_value_get_uint64(ov_value_object_get(value, KEY_FORMAT), UINT32_MAX,
                            &out->major) &&
        (0 < out->major) &&
        (!minor || ov_value_get_uint64(minor, UINT32_MAX, &out->minor));

    copy_printable(out->written_by, sizeof(out->written_by),
                   ov_value_get_string(
                       ov_value_object_get(value, KEY_WRITTEN_BY)));

    ov_value_free(value);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* @param name  OV_DISK_FORMAT_FILE within dfd, or a path */
static format_result read_format(int dfd, const char *name, Format *out) {

    char json[FORMAT_MAX_BYTES + 1] = {0};
    struct stat st = {0};
    size_t have = 0;

    // files without one are of format 1
    *out = (Format){.major = 1};

    int fd = openat(dfd, name,
                    O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return (ENOENT == errno) ? FORMAT_MISSING : FORMAT_UNREADABLE;

    if (0 != fstat(fd, &st)) goto unreadable;

    // a directory of this name, ...
    if (!S_ISREG(st.st_mode)) {
        close(fd);
        return FORMAT_DAMAGED;
    }

    while (have < sizeof(json)) {

        ssize_t bytes = read(fd, json + have, sizeof(json) - have);

        if (bytes < 0) {
            if (EINTR == errno) continue;
            goto unreadable;
        }

        if (0 == bytes) break;
        have += (size_t)bytes;
    }

    close(fd);

    return ((have < sizeof(json)) && format_from_json(json, have, out))
               ? FORMAT_READ
               : FORMAT_DAMAGED;

unreadable:;
    const int error = errno;
    close(fd);
    errno = error;
    return FORMAT_UNREADABLE;
}

/*----------------------------------------------------------------------------*/

static bool check_format(int dfd, const char *name, const char *dir,
                         const char *what) {

    Format format = {0};

    if (!dir) dir = "?";
    if (!what) what = "directory";

    const format_result result = read_format(dfd, name, &format);

    switch (result) {

        case FORMAT_MISSING:
            return true;

        case FORMAT_READ:

            if (OV_DISK_FORMAT >= format.major) return true;

            ov_log_error("%s at %s has format %u, written by openvocs %s: this "
                         "version (%s) knows format %d only. Nothing is read "
                         "or changed there. Use the newer version, or restore "
                         "the backup made before its update.",
                         what, dir, (unsigned)format.major,
                         format.written_by[0] ? format.written_by
                                              : "of a later version",
                         OV_VERSION, OV_DISK_FORMAT);
            errno = 0;
            return false;

        case FORMAT_DAMAGED:

            ov_log_error("%s at %s: the file \"" OV_DISK_FORMAT_FILE "\" is "
                         "damaged, whether this version can read the other "
                         "files is unknown. Nothing is read or changed there. "
                         "If no version later than %s was used, remove it.",
                         what, dir, OV_VERSION);
            errno = 0;
            return false;

        case FORMAT_UNREADABLE:
            break;
    }

    const int error = errno;
    ov_log_error("%s at %s: the file \"" OV_DISK_FORMAT_FILE "\" cannot be "
                 "read (%s). Nothing is read or changed there.",
                 what, dir, ov_arch_strerror(error, (char[128]){0}, 128));
    errno = error;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_disk_format_check_at(int dfd, const char *dir, const char *what) {

    return check_format(dfd, OV_DISK_FORMAT_FILE, dir, what);
}

/*----------------------------------------------------------------------------*/

bool ov_disk_format_check(const char *dir, const char *what) {

    if (!dir || !dir[0]) {
        errno = EINVAL;
        return false;
    }

    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    // no directory: no format
    if ((dfd < 0) && ((ENOENT == errno) || (ENOTDIR == errno))) return true;

    if ((dfd < 0) && (EACCES == errno)) {

        // it may be searched, but not listed: the files can be read
        char path[PATH_MAX] = {0};
        const int size =
            snprintf(path, sizeof(path), "%s/" OV_DISK_FORMAT_FILE, dir);

        if ((0 >= size) || ((int)sizeof(path) <= size)) {
            errno = ENAMETOOLONG;
            return false;
        }

        return check_format(AT_FDCWD, path, dir, what);
    }

    if (dfd < 0) {
        ov_log_error("%s at %s: the directory cannot be opened (%s), whether "
                     "this version can read the files is unknown. Nothing is "
                     "read or changed there.",
                     what ? what : "directory", dir,
                     ov_arch_strerror(errno, (char[128]){0}, 128));
        return false;
    }

    const bool ok = ov_disk_format_check_at(dfd, dir, what);
    close(dfd);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool write_all(int fd, const char *str) {

    size_t left = strlen(str);

    while (0 < left) {

        ssize_t bytes = write(fd, str, left);
        if ((bytes < 0) && (EINTR == errno)) continue;
        if (bytes <= 0) return false;
        str += bytes;
        left -= (size_t)bytes;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_disk_format_write_at(int dfd, const char *dir) {

    const Format own = {.major = OV_DISK_FORMAT, .minor = OV_DISK_FORMAT_MINOR};
    Format format = {0};
    char json[256] = {0};
    char tmp[64] = {0};
    int fd = -1;

    const format_result result =
        read_format(dfd, OV_DISK_FORMAT_FILE, &format);

    if (FORMAT_READ == result) {

        if ((own.major < format.major) ||
            ((own.major == format.major) && (own.minor <= format.minor)))
            return;

    } else if (FORMAT_MISSING != result) {
        return; // refused by the check
    }

    snprintf(json, sizeof(json),
             "{\"" KEY_FORMAT "\":%d,\"" KEY_MINOR "\":%d,\"" KEY_WRITTEN_BY
             "\":\"%s\"}\n",
             OV_DISK_FORMAT, OV_DISK_FORMAT_MINOR, OV_VERSION);

    /* A name of its own: two apps may share a directory. (One left by a power
     * loss is not read by anybody.) */
    snprintf(tmp, sizeof(tmp), "." OV_DISK_FORMAT_FILE ".%08x",
             (unsigned)ov_random_range(0, UINT32_MAX));

    fd = openat(dfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                0600);
    if (fd < 0) goto failed;

    bool ok = write_all(fd, json) && (0 == fsync(fd));
    ok = (0 == close(fd)) && ok;

    if (ok && (0 == renameat(dfd, tmp, dfd, OV_DISK_FORMAT_FILE))) {
        fsync(dfd);
        return;
    }

    unlinkat(dfd, tmp, 0);

failed:
    ov_log_warning("the version of the format of %s is not written: %s",
                   dir ? dir : "?",
                   ov_arch_strerror(errno, (char[128]){0}, 128));
}

/*----------------------------------------------------------------------------*/

void ov_disk_format_write(const char *dir) {

    int dfd =
        (dir && dir[0]) ? open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    if (dfd < 0) return;

    ov_disk_format_write_at(dfd, dir);
    close(dfd);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LIMITS
 *
 *      ------------------------------------------------------------------------
 */

ov_value_config ov_disk_json_limits(void) {

    ov_value_config config = ov_value_config_default();
    config.limits.max_depth = OV_VALUE_MAX_DEPTH_LIMIT;
    config.limits.max_nodes = OV_DISK_JSON_MAX_NODES;
    config.limits.max_string_length = OV_DISK_JSON_MAX_STRING;
    config.limits.max_input_size = OV_DISK_JSON_MAX_BYTES;
    return config;
}

/*----------------------------------------------------------------------------*/

static bool count_nodes(const char *key, ov_value *value, void *data);

static bool count_item(size_t index, ov_value *item, void *data) {

    UNUSED(index);
    return count_nodes(NULL, item, data);
}

/* @returns false as soon as there are too many, or a string is too long */
static bool count_nodes(const char *key, ov_value *value, void *data) {

    UNUSED(key);
    uint64_t *count = data;

    if (OV_DISK_JSON_MAX_NODES < ++(*count)) return false;

    if (ov_value_is_object(value))
        return ov_value_object_for_each(value, count, count_nodes);

    if (ov_value_is_array(value))
        return ov_value_array_for_each(value, count, count_item);

    return !ov_value_is_string(value) ||
           (OV_DISK_JSON_MAX_STRING >= ov_value_get_string_len(value));
}

/*----------------------------------------------------------------------------*/

bool ov_disk_json_fits(const ov_value *value, size_t bytes) {

    uint64_t count = 0;

    if (!value || (OV_DISK_JSON_MAX_BYTES < bytes)) return false;

    // (a value has one byte at least, and one which separates it)
    if ((OV_DISK_JSON_MAX_NODES > bytes) && (OV_DISK_JSON_MAX_STRING > bytes))
        return true;

    // (nothing is changed)
    return count_nodes(NULL, (ov_value *)value, &count);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FILES WHICH ARE NOT USABLE
 *
 *      ------------------------------------------------------------------------
 */

/* Seconds of <name>.damaged-<seconds>, 0 for any other file */
static unsigned long long aside_time(const char *entry, const char *name) {

    const size_t length = strlen(name);
    const size_t suffix = strlen(OV_DISK_DAMAGED_SUFFIX);

    if ((0 != strncmp(entry, name, length)) ||
        (0 != strncmp(entry + length, OV_DISK_DAMAGED_SUFFIX, suffix)))
        return 0;

    const char *digits = entry + length + suffix;
    if ((0 == digits[0]) || (0 != digits[strspn(digits, "0123456789")]))
        return 0;

    return strtoull(digits, NULL, 10);
}

/* Remove the oldest ones, one pass over the directory for each */
static void limit_aside(int dfd, const char *name) {

    for (size_t passes = 0; passes < 1000; passes++) {

        char oldest[NAME_MAX + 1] = {0};
        unsigned long long oldest_time = 0;
        size_t count = 0;

        // (closed by closedir)
        int fd = openat(dfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        DIR *dir = (fd < 0) ? NULL : fdopendir(fd);

        if (!dir) {
            if (0 <= fd) close(fd);
            return;
        }

        const struct dirent *entry = NULL;

        while (NULL != (entry = readdir(dir))) {

            const unsigned long long at = aside_time(entry->d_name, name);
            if (0 == at) continue;

            count++;
            if ((0 != oldest_time) && (at >= oldest_time)) continue;

            oldest_time = at;
            snprintf(oldest, sizeof(oldest), "%s", entry->d_name);
        }

        closedir(dir);

        if (count <= OV_DISK_DAMAGED_MAX) return;
        if (0 != unlinkat(dfd, oldest, 0)) return;

        ov_log_warning("removed the old copy of a damaged file %s", oldest);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_disk_keep_aside(int dfd, const char *name, char *out, size_t size) {

    if ((dfd < 0) || !name || !name[0] || !out) return false;

    const long long now = (long long)time(NULL);

    for (long long i = 0; i < 1000; i++) {

        struct stat st = {0};

        const int length = snprintf(
            out, size, "%s" OV_DISK_DAMAGED_SUFFIX "%lld", name, now + i);
        if ((0 > length) || (size <= (size_t)length)) return false;

        if ((0 == fstatat(dfd, out, &st, AT_SYMLINK_NOFOLLOW)) ||
            (ENOENT != errno))
            continue;

        if (0 != renameat(dfd, name, dfd, out)) return false;

        limit_aside(dfd, name);
        return true;
    }

    return false;
}
