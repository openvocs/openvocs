/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_dir.c
        @author         Michael Beer

        @date           2021-02-12


        ------------------------------------------------------------------------
*/
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // statx, O_PATH
#endif

#include "../../include/ov_dir.h"
#include "../../include/ov_uri.h"
#include "../../include/ov_utils.h"
#include "../../include/ov_string.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

/*----------------------------------------------------------------------------*/

/* A bind mount of a directory of the same file system has the device of the
 * directory it is mounted on: the device tells no mount point there, the
 * number of the mount does. */

#define MOUNT_UNKNOWN UINT64_MAX

#if defined(__linux__)

/* As a kernel or a libc without STATX_MNT_ID (for the tests only) */
static bool g_test_no_statx = false;

/* "mnt_id:" of /proc/self/fdinfo (Linux 3.15), for a kernel before 5.8 or a
 * libc which does not know STATX_MNT_ID */
static uint64_t mount_of_fdinfo(int fd) {

    char path[64] = {0};
    char line[128] = {0};
    uint64_t id = MOUNT_UNKNOWN;

    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);

    FILE *file = fopen(path, "re");
    if (!file)
        return MOUNT_UNKNOWN;

    while ((MOUNT_UNKNOWN == id) && fgets(line, sizeof(line), file)) {

        const char *number = line + strlen("mnt_id:");
        char *end = NULL;

        if (0 != strncmp(line, "mnt_id:", strlen("mnt_id:")))
            continue;

        errno = 0;
        unsigned long long value = strtoull(number, &end, 10);
        if ((0 == errno) && (end != number))
            id = value;
    }

    fclose(file);
    return id;
}

#endif

/* The mount name (within the directory fd, AT_FDCWD for a path) is on, "" for
 * fd itself. MOUNT_UNKNOWN where it cannot be found out: no Linux, or an old
 * one without /proc. */
static uint64_t mount_of(int fd, const char *name) {

    uint64_t id = MOUNT_UNKNOWN;

#if defined(__linux__)

    int err = errno;

#if defined(STATX_MNT_ID)

    struct statx stx = {0};

    if (!g_test_no_statx &&
        (0 == statx(fd, name,
                    AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT,
                    STATX_MNT_ID, &stx)) &&
        (0 != (stx.stx_mask & STATX_MNT_ID)))
        id = stx.stx_mnt_id;

#else

    (void)g_test_no_statx;

#endif

    if (MOUNT_UNKNOWN == id) {

        int at = name[0] ? openat(fd, name, O_PATH | O_NOFOLLOW | O_CLOEXEC)
                         : fd;

        if (0 <= at)
            id = mount_of_fdinfo(at);

        if ((0 <= at) && (at != fd))
            close(at);
    }

    errno = err;

#else

    (void)fd;
    (void)name;

#endif

    return id;
}

/*----------------------------------------------------------------------------*/

/* A level of the walk of remove_at: a directory entered, by its name
 * within the one above and its identity */
typedef struct {
    char *name;
    dev_t dev;
    ino_t ino;
} remove_level;

/* Opens the directory name within parent which fstatat found as st: by
 * O_NOFOLLOW, checked to be the one found. -1 with errno ELOOP or ENOTDIR if
 * it is something else by now (a link, a file), EAGAIN if another
 * directory. */
static int open_dir_checked(int parent, const char *name,
                            const struct stat *st) {

    int fd = openat(parent, name,
                    O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

    if (0 > fd)
        return -1;

    struct stat opened = {0};
    if ((0 != fstat(fd, &opened)) || !S_ISDIR(opened.st_mode) ||
        (opened.st_dev != st->st_dev) || (opened.st_ino != st->st_ino)) {
        close(fd);
        errno = EAGAIN;
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static void free_levels(remove_level *levels, size_t depth) {

    for (size_t i = 0; i < depth; i++) {
        free(levels[i].name);
    }
    free(levels);
}

/*----------------------------------------------------------------------------*/

/* Removes name within the directory parent (AT_FDCWD for a path), a
 * directory with all within. Each directory is opened by its descriptor
 * (O_NOFOLLOW, checked to be the one fstatat found), each entry removed
 * relative to it: a directory which is replaced by a link meanwhile is never
 * followed, the link itself is removed. A directory of another file system
 * (dev) or of another mount (if it is known) is not entered: false (EXDEV).
 *
 * The tree is walked without recursion and with two descriptors at most,
 * whatever its depth (one per level ran out of descriptors, EMFILE): a
 * directory emptied is left by its "..", which has to be the directory it
 * was entered from (dev and inode, else EAGAIN: it was moved meanwhile),
 * and is removed by its name there. The names of the levels are kept on
 * the heap. */
static bool remove_at(int parent, const char *name, dev_t dev,
                      uint64_t mount) {

    struct stat st = {0};

    if (0 != fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW))
        return ENOENT == errno;

    if (!S_ISDIR(st.st_mode))
        return (0 == unlinkat(parent, name, 0)) || (ENOENT == errno);

    if (st.st_dev != dev) {
        errno = EXDEV;
        return false;
    }

    int fd = open_dir_checked(parent, name, &st);

    if (0 > fd) {

        // replaced by something which is no directory since the fstatat
        if ((ELOOP == errno) || (ENOTDIR == errno))
            return (0 == unlinkat(parent, name, 0)) || (ENOENT == errno);

        return ENOENT == errno;
    }

    if (mount != mount_of(fd, "")) {
        close(fd);
        errno = EXDEV;
        return false;
    }

    const dev_t root_dev = st.st_dev;
    const ino_t root_ino = st.st_ino;

    remove_level *levels = NULL;
    size_t depth = 0;
    size_t capacity = 0;

    DIR *dir = fdopendir(fd);
    if (!dir) {
        int err = errno;
        close(fd);
        errno = err;
        return false;
    }

    bool ok = true;

    for (;;) {

        errno = 0;
        struct dirent *entry = readdir(dir);

        if (entry) {

            if ((0 == strcmp(entry->d_name, ".")) ||
                (0 == strcmp(entry->d_name, "..")))
                continue;

            int dfd = dirfd(dir);
            struct stat est = {0};

            if (0 != fstatat(dfd, entry->d_name, &est, AT_SYMLINK_NOFOLLOW)) {
                if (ENOENT == errno)
                    continue;
                ok = false;
                break;
            }

            if (!S_ISDIR(est.st_mode)) {
                if ((0 == unlinkat(dfd, entry->d_name, 0)) ||
                    (ENOENT == errno))
                    continue;
                ok = false;
                break;
            }

            if (est.st_dev != dev) {
                errno = EXDEV;
                ok = false;
                break;
            }

            int child = open_dir_checked(dfd, entry->d_name, &est);

            if (0 > child) {

                if ((ELOOP == errno) || (ENOTDIR == errno)) {
                    if ((0 == unlinkat(dfd, entry->d_name, 0)) ||
                        (ENOENT == errno))
                        continue;
                } else if (ENOENT == errno) {
                    continue;
                }

                ok = false;
                break;
            }

            // mounted there, maybe a directory of the same file system
            if (mount != mount_of(child, "")) {
                close(child);
                errno = EXDEV;
                ok = false;
                break;
            }

            if (depth == capacity) {

                size_t next = capacity ? 2 * capacity : 16;
                remove_level *grown =
                    realloc(levels, next * sizeof(remove_level));

                if (!grown) {
                    close(child);
                    errno = ENOMEM;
                    ok = false;
                    break;
                }

                levels = grown;
                capacity = next;
            }

            char *copy = strdup(entry->d_name);
            if (!copy) {
                close(child);
                errno = ENOMEM;
                ok = false;
                break;
            }

            DIR *next_dir = fdopendir(child);
            if (!next_dir) {
                int err = errno;
                close(child);
                free(copy);
                errno = err;
                ok = false;
                break;
            }

            levels[depth++] = (remove_level){
                .name = copy, .dev = est.st_dev, .ino = est.st_ino};

            closedir(dir);
            dir = next_dir;
            continue;
        }

        if (0 != errno) {
            ok = false;
            break;
        }

        // all within dir is gone

        if (0 == depth)
            break;

        int up = openat(dirfd(dir), "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (0 > up) {
            ok = false;
            break;
        }

        const dev_t up_dev = (1 == depth) ? root_dev : levels[depth - 2].dev;
        const ino_t up_ino = (1 == depth) ? root_ino : levels[depth - 2].ino;

        struct stat ust = {0};
        if ((0 != fstat(up, &ust)) || (ust.st_dev != up_dev) ||
            (ust.st_ino != up_ino)) {
            // moved elsewhere meanwhile: its ".." is another directory
            close(up);
            errno = EAGAIN;
            ok = false;
            break;
        }

        DIR *up_dir = fdopendir(up);
        if (!up_dir) {
            int err = errno;
            close(up);
            errno = err;
            ok = false;
            break;
        }

        closedir(dir);
        dir = up_dir;

        remove_level *done = &levels[--depth];

        bool removed = (0 == unlinkat(dirfd(dir), done->name, AT_REMOVEDIR)) ||
                       (ENOENT == errno);

        free(done->name);
        done->name = NULL;

        if (!removed) {
            ok = false;
            break;
        }

        // entries were removed: read it from its start again
        rewinddir(dir);
    }

    int err = errno;
    closedir(dir);
    free_levels(levels, depth);

    if (!ok) {
        errno = err;
        return false;
    }

    return (0 == unlinkat(parent, name, AT_REMOVEDIR)) || (ENOENT == errno);
}

/*----------------------------------------------------------------------------*/

bool ov_dir_tree_remove(const char *path) {

    struct stat statbuf = {0};
    errno = 0;

    if (0 == path)
        return false;

    /* Without the slashes at its end ("/" stays): "link/" is the directory
     * a link "link" points to, lstat and O_NOFOLLOW do not see the link
     * (the contents of its target were removed). "link" is the link. */
    size_t len = strlen(path);
    while ((len > 1) && ('/' == path[len - 1]))
        len--;

    if (0 == len) {
        errno = ENOENT;
        return false;
    }

    if (len >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return false;
    }

    char name[PATH_MAX] = {0};
    memcpy(name, path, len);
    name[len] = 0;

    /* A last component "." or ".." is not the name of what is removed (it
     * would be the target of a link before it): refused, as by rmdir */
    const char *last = strrchr(name, '/');
    last = last ? last + 1 : name;

    if ((0 == strcmp(last, ".")) || (0 == strcmp(last, ".."))) {
        errno = EINVAL;
        return false;
    }

    /* lstat: a link whose target is gone does exist, and is removed. A link
     * to a directory is removed itself, never what it points to. */
    if (0 != lstat(name, &statbuf))
        return ENOENT == errno;

    if (!S_ISDIR(statbuf.st_mode))
        return 0 == unlink(name);

    /* Never a whole file system: "/" (any spelling, also a chroot's root,
     * whose ".." is itself) and the root of a mount (its ".." is on
     * another device or, of a bind mount, on another mount: its contents
     * would be removed, itself never) */
    if (0 == strcmp(name, "/")) {
        errno = EINVAL;
        return false;
    }

    char up_path[PATH_MAX] = {0};
    int up_len = snprintf(up_path, sizeof(up_path), "%s/..", name);
    if ((0 > up_len) || ((size_t)up_len >= sizeof(up_path))) {
        errno = ENAMETOOLONG;
        return false;
    }

    struct stat upbuf = {0};
    if (0 != stat(up_path, &upbuf))
        return false;

    if ((upbuf.st_dev != statbuf.st_dev) ||
        (upbuf.st_ino == statbuf.st_ino)) {
        errno = EINVAL;
        return false;
    }

    const uint64_t mount = mount_of(AT_FDCWD, up_path);

    if (mount != mount_of(AT_FDCWD, name)) {
        errno = EINVAL;
        return false;
    }

    return remove_at(AT_FDCWD, name, statbuf.st_dev, mount);
}

/*----------------------------------------------------------------------------*/

static mode_t get_path_mode(char const *path) {
    // Returns 0 if path does not exist

    struct stat statbuf = {0};
    if (stat(path, &statbuf)) {

        /* Does not exist */
        return 0;
    }

    return statbuf.st_mode;
}

/*----------------------------------------------------------------------------*/

static bool our_mkdir(char const *path) {

    /* Our directories hold logs, configs and recordings: the owner and the
     * group, nobody else (0750, less if the umask says so) */
    if (0 == mkdir(path, S_IRWXU | S_IRGRP | S_IXGRP))
        return true;

    /* Created by someone else since we looked: it is there, which is
     * what was asked for. */
    if (EEXIST != errno)
        return false;

    if (S_ISDIR(get_path_mode(path)))
        return true;

    errno = ENOTDIR;
    return false;
}

/*----------------------------------------------------------------------------*/

static bool mkdir_recursive(char *path) {
    // Modifies path

    bool result = false;

    if (0 == path)
        goto error;

    mode_t path_mode = get_path_mode(path);

    /* Special cases */

    /* 1. Path exists */
    if (0 != path_mode) {

        if (S_ISDIR(path_mode))
            return true;

        errno = ENOTDIR;
        return false;
    }

    char *last_occurrence = strrchr(path, '/');

    /* 2: one relative dir, no path separator */
    if (0 == last_occurrence) {
        result = our_mkdir(path);
        goto finish;
    }

    /* 3. Absolute path, one tier */
    if (last_occurrence == path) {

        result = our_mkdir(path);
        goto finish;
    }

    /* General case: Path separator found ... */

    /* 'Cut' path at second last dir */
    *last_occurrence = 0;

    if (!mkdir_recursive(path)) {

        int err = errno; // (for the caller, not of the log)
        ov_log_error("Could not create %s", path);
        errno = err;
        goto error;
    }

    /* Now, path minus last dir exists,
     * 'append' last path component again and create entire path
     */

    *last_occurrence = '/';

    result = our_mkdir(path);

finish:

    return result;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_dir_tree_create(char const *path) {

    if (0 == path)
        goto error;

    char clean[PATH_MAX] = {0};

    // whatever the path is: it is there
    if (S_ISDIR(get_path_mode(path)))
        return true;

    /* A relative path may start above the working directory, e.g. ../logs:
     * these segments are kept. */

    size_t up = 0;

    for (;;) {

        if (0 == strncmp(path + up, "../", 3))
            up += 3;
        else if (0 == strncmp(path + up, "./", 2))
            up += 2;
        else
            break;

        up += strspn(path + up, "/");
    }

    if (up >= sizeof(clean))
        goto error;

    memcpy(clean, path, up);

    char rest[PATH_MAX] = {0};

    if (!ov_uri_path_remove_dot_segments(path + up, rest) ||
        (up + strlen(rest) >= sizeof(clean)))
        goto error;

    memcpy(clean + up, rest, strlen(rest) + 1);

    size_t len = strlen(clean);

    if (0 == len)
        goto error;

    if ((1 < len) && ('/' == clean[len - 1]))
        clean[len - 1] = 0;

    char *path_copy = strdup(clean);

    if (0 == path_copy)
        goto error;

    bool result = mkdir_recursive(path_copy);

    free(path_copy);

    return result;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_dir_access_to_path(const char *path) {

    struct stat statbuf = {0};
    errno = 0;

    if (!path)
        goto error;

    if (0 != stat(path, &statbuf))
        goto error;

    mode_t mode = statbuf.st_mode & S_IFMT;

    if (mode != S_IFDIR)
        goto error;

    if (0 != access(path, F_OK))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_dir_sync(const char *path) {

    if (!path)
        return false;

    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (0 > fd)
        return false;

    // (ENOTSUP and EOPNOTSUPP are two errors on macOS)
    bool ok = (0 == fsync(fd)) || (EINVAL == errno) || (ENOTSUP == errno) ||
              (EOPNOTSUPP == errno);
    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

char *ov_dir_get_newest_file(const char *inpath){

    char *filename = NULL;
    if (!inpath) goto error;

    DIR *dir = opendir(inpath);
    if (dir == NULL) goto error;

    int dfd = dirfd(dir);
    if (0 > dfd) {
        closedir(dir);
        goto error;
    }

    struct dirent *entry;
    struct stat file_stat;
    char newest_file[PATH_MAX] = "";
    time_t latest_time = 0;
    int found = 0;

    while ((entry = readdir(dir)) != NULL) {

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        if (fstatat(dfd, entry->d_name, &file_stat, AT_SYMLINK_NOFOLLOW) == 0) {

            if (S_ISREG(file_stat.st_mode)) {

                if (!found || file_stat.st_mtime > latest_time) {
                    latest_time = file_stat.st_mtime;
                    strncpy(newest_file, entry->d_name, sizeof(newest_file) - 1);
                    newest_file[sizeof(newest_file) - 1] = '\0';
                    found = 1;
                }
            }
        }
    }

    closedir(dir);

    // Output results
    if (found) {
        filename = ov_string_dup(newest_file);
        return filename;
    }
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_dir_for_each_file(
    const char *inpath,
    bool (*cb)(const char *name, size_t size, void *userdata),
    void *userdata) {

    if (!inpath || !cb) return false;

    DIR *dir = opendir(inpath);
    if (dir == NULL) return false;

    int dfd = dirfd(dir);
    if (0 > dfd) {
        closedir(dir);
        return false;
    }

    struct dirent *entry;
    struct stat file_stat;

    bool ok = true;

    while ((entry = readdir(dir)) != NULL) {

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        if (fstatat(dfd, entry->d_name, &file_stat, AT_SYMLINK_NOFOLLOW) == 0) {

            if (S_ISREG(file_stat.st_mode)) {
                size_t sz = file_stat.st_size > 0
                                ? (size_t)file_stat.st_size
                                : 0;
                if (!cb(entry->d_name, sz, userdata)) {
                    ok = false;
                    break;
                }
            }
        }
    }

    closedir(dir);

    return ok;
}