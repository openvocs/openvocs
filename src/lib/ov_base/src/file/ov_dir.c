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
#include "../../include/ov_dir.h"
#include "../../include/ov_uri.h"
#include "../../include/ov_utils.h"
#include "../../include/ov_string.h"

#include <ftw.h>
#include <limits.h>
#include <stdint.h>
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

static int delete_node(char const *path, const struct stat *sb, int typeflag,
                       struct FTW *ftwbuf) {

    UNUSED(sb);
    UNUSED(typeflag);
    UNUSED(ftwbuf);

    int retval = remove(path);

    return retval;
}

/*----------------------------------------------------------------------------*/

bool ov_dir_tree_remove(const char *path) {

    struct stat statbuf = {0};
    errno = 0;

    if (0 == path)
        return false;

    /* lstat: a link whose target is gone does exist, and is removed.
     * stat followed it and reported it as removed. */
    if (0 != lstat(path, &statbuf))
        return ENOENT == errno;

    /* Not a directory: nothing to walk through. nftw of macOS fails for a
     * link whose target is gone. */
    if (!S_ISDIR(statbuf.st_mode))
        return 0 == remove(path);

    if (0 !=
        nftw(path, delete_node, FOPEN_MAX, FTW_DEPTH | FTW_MOUNT | FTW_PHYS)) {
        return false;
    }

    return true;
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
    return (EEXIST == errno) && S_ISDIR(get_path_mode(path));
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

        return S_ISDIR(path_mode);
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

        ov_log_error("Could not create %s", path);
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

    bool ok = (0 == fsync(fd)) || (EINVAL == errno) || (ENOTSUP == errno);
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