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
        @file           ov_dir_test.c
        @author         Markus Töpfer

        @date           2021-02-12


        ------------------------------------------------------------------------
*/
/* fstatat of ov_dir_tree_remove, to swap a directory for a link right after
 * it was checked (the race of a symlink swap) */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // as ov_dir.c, unshare
#endif
#include <fcntl.h>
#include <sys/stat.h>
static int test_fstatat(int fd, const char *name, struct stat *st, int flags);
#define fstatat test_fstatat
#include "ov_dir.c"
#undef fstatat

static struct {
    const char *name; // swapped when checked
    const char *moved; // where the directory goes (absolute)
    const char *link_to; // the link's target
    bool done;
} swap;

/* when name is checked, from is renamed to to (absolute paths) */
static struct {
    const char *name;
    const char *from;
    const char *to;
    bool done;
} move;

/* set while ov_dir_tree_remove is asked to remove a whole file system: it
 * must be refused before anything is looked at below it, a test which
 * failed must not remove anything */
static struct {
    bool active;
    bool reached;
} guard;

static int test_fstatat(int fd, const char *name, struct stat *st, int flags) {

    if (guard.active) {
        guard.reached = true;
        errno = EPERM;
        return -1;
    }

    int r = fstatat(fd, name, st, flags);

    if ((0 == r) && move.name && !move.done && (0 == strcmp(name, move.name))) {
        move.done = true;
        if (0 != rename(move.from, move.to))
            return -1;
    }

    if ((0 == r) && swap.name && !swap.done && (0 == strcmp(name, swap.name))) {
        swap.done = true;
        if ((0 != renameat(fd, name, AT_FDCWD, swap.moved)) ||
            (0 != symlinkat(swap.link_to, fd, name)))
            return -1;
    }
    return r;
}
#include <ov_test/ov_test.h>
#include <ov_test/ov_test_file.h>

#include "../../include/ov_file.h"
#include <limits.h>
#include "../../include/ov_random.h"
#include "../../include/ov_string.h"
#include <unistd.h>
#include <sys/resource.h>

#if defined(__linux__)
#include <sched.h>
#include <sys/mount.h>
#include <sys/wait.h>
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static bool refused_whole_fs(const char *path) {

    guard.active = true;
    guard.reached = false;
    errno = 0;
    bool removed = ov_dir_tree_remove(path);
    int err = errno;
    guard.active = false;
    return !removed && (EINVAL == err) && !guard.reached;
}

/*----------------------------------------------------------------------------*/

int test_ov_dir_tree_remove_root(void) {

    testrun(refused_whole_fs("/"));
    testrun(refused_whole_fs("//"));
    testrun(refused_whole_fs("///"));

    // the root of a mount (devfs, devtmpfs) when it is one here
    struct stat root = {0};
    struct stat dev = {0};
    testrun(0 == stat("/", &root));
    if ((0 == lstat("/dev", &dev)) && S_ISDIR(dev.st_mode) &&
        (dev.st_dev != root.st_dev)) {
        testrun(refused_whole_fs("/dev"));
        testrun(refused_whole_fs("/dev/"));
    }

    // an ordinary directory is still removed
    char *dir = ov_test_temp_dir(NULL);
    testrun(dir);
    testrun(ov_dir_tree_remove(dir));
    testrun(access(dir, F_OK) != 0);
    free(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#if defined(__linux__)

/* In a process with mounts of its own. @returns 0, 77 (no mounts here), or
 * the number of what is wrong */
static int bind_mount_checks(const char *base) {

    char source[PATH_MAX] = {0};
    char keep[PATH_MAX] = {0};
    char tree[PATH_MAX] = {0};
    char nested[PATH_MAX] = {0};
    char root[PATH_MAX] = {0};
    snprintf(source, sizeof(source), "%s/source", base);
    snprintf(keep, sizeof(keep), "%s/source/sub/keep", base);
    snprintf(tree, sizeof(tree), "%s/tree", base);
    snprintf(nested, sizeof(nested), "%s/tree/a/mount", base);
    snprintf(root, sizeof(root), "%s/root", base);

    if ((0 != unshare(CLONE_NEWNS)) ||
        (0 != mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL)) ||
        (0 != mount(source, nested, NULL, MS_BIND, NULL)) ||
        (0 != mount(source, root, NULL, MS_BIND, NULL)))
        return 77;

    struct stat of_tree = {0};
    struct stat of_mount = {0};
    if ((0 != stat(tree, &of_tree)) || (0 != stat(nested, &of_mount)) ||
        (of_tree.st_dev != of_mount.st_dev))
        return 1; // no device tells it

    // with statx, and with /proc/self/fdinfo
    for (int i = 0; i < 2; i++) {

        g_test_no_statx = (1 == i);

        errno = 0;
        if (ov_dir_tree_remove(tree) || (EXDEV != errno))
            return 2 + 10 * i;
        if (0 != access(keep, F_OK))
            return 3 + 10 * i;

        errno = 0;
        if (ov_dir_tree_remove(root) || (EINVAL != errno))
            return 4 + 10 * i;
        if (0 != access(keep, F_OK))
            return 5 + 10 * i;

        // a directory within a mount is an ordinary one
        char inner[PATH_MAX] = {0};
        snprintf(inner, sizeof(inner), "%s/inner", root);
        if ((0 != mkdir(inner, 0700)) || !ov_dir_tree_remove(inner) ||
            (0 == access(inner, F_OK)))
            return 6 + 10 * i;
    }

    // no longer mounted: removed
    if ((0 != umount(nested)) || !ov_dir_tree_remove(tree) ||
        (0 == access(tree, F_OK)))
        return 7;

    return (0 == access(keep, F_OK)) ? 0 : 8;
}

#endif

/* A bind mount of a directory of the same file system was emptied */
static int check_tree_remove_bind_mount(void) {

#if defined(__linux__)

    char base[] = "/tmp/ov_dir_bind_XXXXXX";
    testrun(mkdtemp(base));

    static const char *dirs[] = {"source", "source/sub", "tree", "tree/a",
                                 "tree/a/mount", "root"};
    char path[PATH_MAX] = {0};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", base, dirs[i]);
        testrun(0 == mkdir(path, 0700));
    }
    snprintf(path, sizeof(path), "%s/source/sub/keep", base);
    testrun(OV_FILE_SUCCESS ==
            ov_file_write(path, (const uint8_t *)"keep", 4, "w"));

    fflush(0);
    pid_t pid = fork();
    testrun(0 <= pid);
    if (0 == pid)
        _exit(bind_mount_checks(base));

    int status = 0;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(ov_dir_tree_remove(base));
    testrun(WIFEXITED(status));

    if (77 == WEXITSTATUS(status))
        return testrun_log_skipped("no bind mount, not root?");

    testrun(0 == WEXITSTATUS(status), "bind_mount_checks: %i",
            WEXITSTATUS(status));
    return testrun_log_success();

#else

    return testrun_log_skipped("bind mounts of Linux are needed");

#endif
}

/*----------------------------------------------------------------------------*/

int test_ov_dir_tree_remove(void) {

    char *path = ov_test_get_resource_path("save");
    fprintf(stdout, "using path %s", path);

    char *sub1 = ov_test_get_resource_path("save/1");
    char *sub2 = ov_test_get_resource_path("save/2");
    char *sub3 = ov_test_get_resource_path("save/3");

    char *sub1_1 = ov_test_get_resource_path("save/1/1");
    char *sub1_2 = ov_test_get_resource_path("save/1/2");
    char *sub1_3 = ov_test_get_resource_path("save/1/3");

    char file[10][PATH_MAX] = {0};

    snprintf(file[0], PATH_MAX, "%s/%s", path, "file1");
    snprintf(file[1], PATH_MAX, "%s/%s", path, "file2");
    snprintf(file[2], PATH_MAX, "%s/%s", path, "file3");
    snprintf(file[3], PATH_MAX, "%s/%s", sub1, "file1");
    snprintf(file[4], PATH_MAX, "%s/%s", sub2, "file1");
    snprintf(file[5], PATH_MAX, "%s/%s", sub3, "file1");
    snprintf(file[6], PATH_MAX, "%s/%s", sub1_1, "file1");
    snprintf(file[7], PATH_MAX, "%s/%s", sub1_2, "file2");
    snprintf(file[8], PATH_MAX, "%s/%s", sub1_3, "file3.1");
    snprintf(file[9], PATH_MAX, "%s/%s", sub1_3, "file3.2");

    testrun(access(path, F_OK) != 0);
    testrun(!ov_dir_tree_remove(NULL));

    // no existing
    testrun(ov_dir_tree_remove(path));

    // top level only
    testrun(0 == mkdir(path, 0740));
    testrun(access(path, F_OK) == 0);
    testrun(ov_dir_tree_remove(path));
    testrun(access(path, F_OK) != 0);

    // top level with files
    testrun(0 == mkdir(path, 0740));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[0], (uint8_t *)"0", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[1], (uint8_t *)"1", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[2], (uint8_t *)"2", 1, "w"));
    testrun(access(path, F_OK) == 0);
    testrun(access(file[0], F_OK) == 0);
    testrun(access(file[1], F_OK) == 0);
    testrun(access(file[2], F_OK) == 0);
    testrun(ov_dir_tree_remove(path));
    testrun(access(path, F_OK) != 0);
    testrun(access(file[0], F_OK) != 0);
    testrun(access(file[1], F_OK) != 0);
    testrun(access(file[2], F_OK) != 0);

    // top level with subfolders and files
    testrun(0 == mkdir(path, 0740));
    testrun(0 == mkdir(sub1, 0740));
    testrun(0 == mkdir(sub2, 0740));
    testrun(0 == mkdir(sub3, 0740));
    testrun(access(path, F_OK) == 0);
    testrun(access(sub1, F_OK) == 0);
    testrun(access(sub2, F_OK) == 0);
    testrun(access(sub3, F_OK) == 0);
    testrun(OV_FILE_SUCCESS == ov_file_write(file[0], (uint8_t *)"0", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[1], (uint8_t *)"1", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[2], (uint8_t *)"2", 1, "w"));
    testrun(access(file[0], F_OK) == 0);
    testrun(access(file[1], F_OK) == 0);
    testrun(access(file[2], F_OK) == 0);
    testrun(ov_dir_tree_remove(path));
    testrun(access(path, F_OK) != 0);
    testrun(access(sub1, F_OK) != 0);
    testrun(access(sub2, F_OK) != 0);
    testrun(access(sub3, F_OK) != 0);
    testrun(access(file[0], F_OK) != 0);
    testrun(access(file[1], F_OK) != 0);
    testrun(access(file[2], F_OK) != 0);

    // top level with subfolders and files in subfolder
    testrun(0 == mkdir(path, 0740));
    testrun(0 == mkdir(sub1, 0740));
    testrun(0 == mkdir(sub2, 0740));
    testrun(0 == mkdir(sub3, 0740));
    testrun(access(path, F_OK) == 0);
    testrun(access(sub1, F_OK) == 0);
    testrun(access(sub2, F_OK) == 0);
    testrun(access(sub3, F_OK) == 0);
    testrun(OV_FILE_SUCCESS == ov_file_write(file[0], (uint8_t *)"0", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[1], (uint8_t *)"1", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[2], (uint8_t *)"2", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[3], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[4], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[5], (uint8_t *)"x", 1, "w"));
    testrun(access(file[0], F_OK) == 0);
    testrun(access(file[1], F_OK) == 0);
    testrun(access(file[2], F_OK) == 0);
    testrun(access(file[3], F_OK) == 0);
    testrun(access(file[4], F_OK) == 0);
    testrun(access(file[5], F_OK) == 0);
    testrun(ov_dir_tree_remove(path));
    testrun(access(path, F_OK) != 0);
    testrun(access(sub1, F_OK) != 0);
    testrun(access(sub2, F_OK) != 0);
    testrun(access(sub3, F_OK) != 0);
    testrun(access(file[0], F_OK) != 0);
    testrun(access(file[1], F_OK) != 0);
    testrun(access(file[2], F_OK) != 0);
    testrun(access(file[3], F_OK) != 0);
    testrun(access(file[4], F_OK) != 0);
    testrun(access(file[5], F_OK) != 0);

    // top level with subfolders with subfolder and files
    testrun(0 == mkdir(path, 0740));
    testrun(0 == mkdir(sub1, 0740));
    testrun(0 == mkdir(sub2, 0740));
    testrun(0 == mkdir(sub3, 0740));
    testrun(0 == mkdir(sub1_1, 0740));
    testrun(0 == mkdir(sub1_2, 0740));
    testrun(0 == mkdir(sub1_3, 0740));
    testrun(access(path, F_OK) == 0);
    testrun(access(sub1, F_OK) == 0);
    testrun(access(sub2, F_OK) == 0);
    testrun(access(sub3, F_OK) == 0);
    testrun(access(sub1_1, F_OK) == 0);
    testrun(access(sub1_2, F_OK) == 0);
    testrun(access(sub1_3, F_OK) == 0);
    testrun(OV_FILE_SUCCESS == ov_file_write(file[0], (uint8_t *)"0", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[1], (uint8_t *)"1", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[2], (uint8_t *)"2", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[3], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[4], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[5], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[6], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[7], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[8], (uint8_t *)"x", 1, "w"));
    testrun(OV_FILE_SUCCESS == ov_file_write(file[9], (uint8_t *)"x", 1, "w"));
    testrun(access(file[0], F_OK) == 0);
    testrun(access(file[1], F_OK) == 0);
    testrun(access(file[2], F_OK) == 0);
    testrun(access(file[3], F_OK) == 0);
    testrun(access(file[4], F_OK) == 0);
    testrun(access(file[5], F_OK) == 0);
    testrun(access(file[6], F_OK) == 0);
    testrun(access(file[7], F_OK) == 0);
    testrun(access(file[8], F_OK) == 0);
    testrun(access(file[9], F_OK) == 0);
    testrun(ov_dir_tree_remove(path));
    testrun(access(path, F_OK) != 0);
    testrun(access(sub1, F_OK) != 0);
    testrun(access(sub2, F_OK) != 0);
    testrun(access(sub3, F_OK) != 0);
    testrun(access(sub1_1, F_OK) != 0);
    testrun(access(sub1_2, F_OK) != 0);
    testrun(access(sub1_3, F_OK) != 0);
    testrun(access(file[0], F_OK) != 0);
    testrun(access(file[1], F_OK) != 0);
    testrun(access(file[2], F_OK) != 0);
    testrun(access(file[3], F_OK) != 0);
    testrun(access(file[4], F_OK) != 0);
    testrun(access(file[5], F_OK) != 0);
    testrun(access(file[6], F_OK) != 0);
    testrun(access(file[7], F_OK) != 0);
    testrun(access(file[8], F_OK) != 0);
    testrun(access(file[9], F_OK) != 0);

    path = ov_data_pointer_free(path);
    sub1 = ov_data_pointer_free(sub1);
    sub2 = ov_data_pointer_free(sub2);
    sub3 = ov_data_pointer_free(sub3);
    sub1_1 = ov_data_pointer_free(sub1_1);
    sub1_2 = ov_data_pointer_free(sub1_2);
    sub1_3 = ov_data_pointer_free(sub1_3);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool collapse_to_path(char const **dirs, char *target_path,
                             size_t const target_length) {

    memset(target_path, 0, target_length);

    size_t remaining_bytes = target_length;

    while (0 != *dirs) {

        if (remaining_bytes < 1) {

            return false;
        }

        if (target_path != strcat(target_path, "/")) {

            return false;
        }

        remaining_bytes += 1;

        const size_t len_dir = strlen(*dirs);

        if (remaining_bytes < len_dir) {

            return false;
        }

        if (target_path != strcat(target_path, *dirs)) {

            return false;
        }

        remaining_bytes -= len_dir;

        ++dirs;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool path_exists(char const *path) {

    struct stat buf = {0};

    if (0 != stat(path, &buf)) {

        return false;
    }

    return S_ISDIR(buf.st_mode);
}

/*----------------------------------------------------------------------------*/

static char **dirs_copy(char **dirs, size_t dirs_len) {

    const size_t len = sizeof(char *) * dirs_len;
    char **copy = calloc(1, len);
    memcpy(copy, dirs, len);

    return copy;
}

/*----------------------------------------------------------------------------*/

static bool switch_to_temp_dir(char *old_cwd) {

    char *tempdir = ov_test_temp_dir(0);

    bool ok = (0 != tempdir) && (0 != getcwd(old_cwd, PATH_MAX)) &&
              (0 == chdir(tempdir));

    if (!ok) {
        fprintf(stderr, "Could not change cwd\n");
        rmdir(tempdir);
    }

    char cwd[PATH_MAX + 1] = {0};
    testrun(0 != getcwd(cwd, sizeof(cwd)));

    fprintf(stderr, "Temp dir: %s  - Current working dir: %s\n",
            ov_string_sanitize(tempdir), ov_string_sanitize(cwd));

    ov_free(tempdir);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool drop_temp_dir_and_restore(char const *old_cwd) {

    char cwd[PATH_MAX + 1] = {0};

    return (0 != old_cwd) && (0 != getcwd(cwd, sizeof(cwd))) &&
           (0 == chdir(old_cwd)) && (0 == rmdir(cwd));
}

/*----------------------------------------------------------------------------*/

static int test_ov_dir_tree_create(void) {

    char cwd[PATH_MAX] = {0};
    testrun(switch_to_temp_dir(cwd));

    char path[PATH_MAX] = {0};

    testrun(!ov_dir_tree_create(0));

    /* Special case: path exists, but is no dir */

    int tmp_fd = ov_test_file_tmp_write((const uint8_t *)"", 1, path);
    testrun(0 < tmp_fd);
    close(tmp_fd);

    testrun(!ov_dir_tree_create(path));

    unlink(path);

    /* sequence of dirs, last entry must be 0 */
    char *dirs[5] = {0};
    const size_t dirs_len = sizeof(dirs) / sizeof(dirs[0]);

    /* This dir definitely exists */
    dirs[0] = strdup("tmp");

    collapse_to_path((char const **)dirs, path, sizeof(path));

    testrun(path_exists(path));
    testrun(ov_dir_tree_create(path));
    testrun(path_exists(path));
    testrun(ov_dir_tree_create(path));
    testrun(path_exists(path));

    for (size_t i = 1; i < dirs_len - 1; ++i) {

        testrun(ov_random_string(&dirs[i], 2 + i, 0));
    }

    collapse_to_path((char const **)dirs, path, sizeof(path));

    testrun(!path_exists(path));

    fprintf(stderr, "Creating %s\n", path);

    testrun(ov_dir_tree_create(path));
    testrun(path_exists(path));

    char **abs_dirs = dirs_copy(dirs, dirs_len);

    for (size_t i = dirs_len - 1; i > 0; --i) {

        collapse_to_path((char const **)abs_dirs, path, sizeof(path));

        fprintf(stderr, "Removing %s\n", path);

        rmdir(path);

        abs_dirs[i] = 0;
    }

    free(abs_dirs);
    abs_dirs = 0;

    /* Special cases */

    /* 1. relative path */

    collapse_to_path((char const **)dirs, path, sizeof(path));
    char const *rel_path = path + 1;

    testrun(!path_exists(rel_path));

    fprintf(stderr, "Creating %s\n", rel_path);

    testrun(ov_dir_tree_create(rel_path));
    testrun(path_exists(rel_path));
    // check recreate with same path and success
    testrun(ov_dir_tree_create(rel_path));
    testrun(path_exists(rel_path));

    char **rel_dirs = dirs_copy(dirs, dirs_len);

    /* Remove rel dirs & free dir strings */
    for (ssize_t i = dirs_len - 2; i >= 0; --i) {

        collapse_to_path((char const **)rel_dirs, path, sizeof(path));
        rel_path = path + 1;

        char cwd[PATH_MAX] = {0};
        if (0 == getcwd(cwd, sizeof(cwd)))
            cwd[0] = 0;
        fprintf(stderr, "(cwd: %s) Removing %s\n", ov_string_sanitize(cwd),
                rel_path);

        testrun(0 == rmdir(rel_path));
        rel_dirs[i] = 0;
    }

    free(rel_dirs);
    rel_dirs = 0;

    /* 2. relative path: single tier */

    testrun(!path_exists(dirs[0]));

    fprintf(stderr, "Creating %s\n", dirs[0]);

    testrun(ov_dir_tree_create(dirs[0]));
    testrun(path_exists(dirs[0]));

    fprintf(stderr, "Removing %s\n", dirs[0]);
    testrun(0 == rmdir(dirs[0]));

    for (ssize_t i = dirs_len - 2; i >= 0; --i) {

        free(dirs[i]);
        dirs[i] = 0;
    }

    /* An absolute path, in a directory of its own: a fixed one in /tmp was
     * left behind, and another user could not run the test any more */
    char base[] = "/tmp/ov_dir_create_XXXXXX";
    testrun(mkdtemp(base));

    char check_path[sizeof(base) + 40] = {0};
    snprintf(check_path, sizeof(check_path), "%s/some19dis2nfsdnölq3rdadj42rj",
             base);

    memset(path, 0, PATH_MAX);
    strcat(path, check_path);
    strcat(path, "///////////////");

    testrun(ov_dir_tree_remove(check_path));
    testrun(!path_exists(check_path));
    testrun(ov_dir_tree_create(path));
    testrun(path_exists(check_path));
    testrun(ov_dir_tree_remove(check_path));

    memset(path, 0, PATH_MAX);
    strcat(path, check_path);
    strcat(path, "//something////////x///y//");

    char expect[PATH_MAX] = {0};
    snprintf(expect, PATH_MAX, "%s/something/x/y", check_path);

    testrun(ov_dir_tree_remove(expect));
    testrun(!path_exists(expect));
    testrun(ov_dir_tree_create(path));
    testrun(path_exists(expect));
    testrun(ov_dir_tree_remove(expect));
    testrun(ov_dir_tree_remove(base));

    // Restore original cwd
    drop_temp_dir_and_restore(cwd);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dir_access_to_path(void) {

    char *path = ov_test_get_resource_path("dir");
    char *file = ov_test_get_resource_path("file");

    testrun(ov_dir_tree_remove(path));

    testrun(OV_FILE_SUCCESS == ov_file_write(file, (uint8_t *)"1", 1, "w"));
    testrun(0 == access(file, F_OK));

    testrun(!ov_dir_access_to_path(NULL));
    testrun(!ov_dir_access_to_path(path));

    testrun(0 == mkdir(path, 0740));
    testrun(ov_dir_access_to_path(path));

    // file is not dir
    testrun(0 == access(file, F_OK));
    testrun(!ov_dir_access_to_path(file));

    // TBD access rights tests

    unlink(file);

    testrun(ov_dir_tree_remove(path));

    file = ov_data_pointer_free(file);
    path = ov_data_pointer_free(path);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

struct test_file_entry {
    size_t count;
    char last_name[256];
    size_t last_size;
};

static bool cb_collect_file(const char *name, size_t size, void *userdata) {
    struct test_file_entry *e = userdata;
    e->count++;
    snprintf(e->last_name, sizeof(e->last_name), "%s", name);
    e->last_size = size;
    return true;
}

int check_get_file_names(void) {

    char *path = ov_test_get_resource_path("check_names");
    testrun(path);
    ov_dir_tree_remove(path);
    testrun(ov_dir_tree_create(path));

    char file[PATH_MAX] = {0};
    snprintf(file, sizeof(file), "%s/a.txt", path);
    FILE *fp = fopen(file, "w");
    testrun(fp);
    testrun(3 == fwrite("abc", 1, 3, fp));
    fclose(fp);

    struct test_file_entry entry = {0};
    testrun(ov_dir_for_each_file(path, cb_collect_file, &entry));
    testrun(1 == entry.count);
    testrun(0 == strcmp(entry.last_name, "a.txt"));
    testrun(3 == entry.last_size);

    // a directory which cannot be opened returns false
    snprintf(file, sizeof(file), "%s/missing", path);
    entry = (struct test_file_entry){0};
    testrun(!ov_dir_for_each_file(file, cb_collect_file, &entry));
    testrun(0 == entry.count);

    testrun(ov_dir_tree_remove(path));
    free(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_dangling_link_and_root(void) {

    /* A link whose target is gone is removed, not just reported as
     * removed. */

    char dir[] = "/tmp/ov_dir_test_XXXXXX";
    testrun(mkdtemp(dir));

    char link[PATH_MAX] = {0};
    char target[PATH_MAX] = {0};
    snprintf(link, sizeof(link), "%s/link", dir);
    snprintf(target, sizeof(target), "%s/no_such_target", dir);

    testrun(0 == symlink(target, link));

    struct stat sb = {0};
    testrun(0 == lstat(link, &sb));
    testrun(0 != stat(link, &sb));

    testrun(ov_dir_tree_remove(link));
    testrun(0 != lstat(link, &sb));

    // nothing there: still fine
    testrun(ov_dir_tree_remove(link));

    // a directory which exists, with and without the / at its end
    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/a/b/", dir);
    testrun(ov_dir_tree_create(path));
    testrun(ov_dir_tree_create(path));
    snprintf(path, sizeof(path), "%s/a/b", dir);
    testrun(ov_dir_tree_create(path));
    testrun(0 == stat(path, &sb));
    testrun(S_ISDIR(sb.st_mode));

    // the root is no empty path
    testrun(ov_dir_tree_create("/"));

    /* Above the working directory, and the directory itself. The ones which
     * start with ".." are taken too, if they exist. */
    char cwd[PATH_MAX] = {0};
    testrun(getcwd(cwd, sizeof(cwd)));
    testrun(0 == chdir(path)); // dir/a/b
    testrun(ov_dir_tree_create("."));
    testrun(ov_dir_tree_create(".."));
    testrun(ov_dir_tree_create("../b"));
    testrun(ov_dir_tree_create("../c/d"));
    testrun(0 == stat("../c/d", &sb));
    testrun(S_ISDIR(sb.st_mode));
    testrun(ov_dir_tree_create("./..//../e/x/../f/"));
    testrun(0 == stat("../../e/f", &sb));
    testrun(0 != stat("../../e/x", &sb));
    testrun(ov_dir_tree_create("..g"));
    testrun(0 == stat("..g", &sb));
    // within the path: not above its start
    testrun(!ov_dir_tree_create("h/../../i"));
    testrun(!ov_dir_tree_create(""));
    testrun(0 == chdir(cwd));

    testrun(ov_dir_tree_remove(dir));
    testrun(0 != lstat(dir, &sb));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_sync(void) {

    testrun(!ov_dir_sync(NULL));
    testrun(!ov_dir_sync("/does/not/exist"));
    testrun(!ov_dir_sync(__FILE__));
    testrun(ov_dir_sync("."));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_tree_create_mode(void) {

    char base[] = "/tmp/ov_dir_mode_XXXXXX";
    testrun(0 != mkdtemp(base));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/a/b", base);

    mode_t old = umask(022);
    bool ok = ov_dir_tree_create(path);
    umask(old);
    testrun(ok);

    /* owner and group only, each level */
    struct stat st = {0};
    testrun(0 == stat(path, &st));
    testrun(0750 == (st.st_mode & 0777));

    snprintf(path, sizeof(path), "%s/a", base);
    testrun(0 == stat(path, &st));
    testrun(0750 == (st.st_mode & 0777));

    testrun(ov_dir_tree_remove(base));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool touch(const char *dir, const char *name) {

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *fp = fopen(path, "w");
    if (!fp) return false;
    fclose(fp);
    return true;
}

/* A directory within the tree replaced by a link to another directory after
 * it was checked: the link is removed, not what it points to (with nftw and
 * remove() by path the files of the target were deleted) */
static int check_tree_remove_symlink_swap(void) {

    char base[] = "/tmp/ov_dir_swap_XXXXXX";
    testrun(mkdtemp(base));

    char tree[PATH_MAX] = {0};
    char sub[PATH_MAX] = {0};
    char victim[PATH_MAX] = {0};
    char moved[PATH_MAX] = {0};
    snprintf(tree, sizeof(tree), "%s/tree", base);
    snprintf(sub, sizeof(sub), "%s/tree/sub", base);
    snprintf(victim, sizeof(victim), "%s/victim", base);
    snprintf(moved, sizeof(moved), "%s/moved", base);

    testrun(ov_dir_tree_create(sub));
    testrun(touch(sub, "a"));
    testrun(ov_dir_tree_create(victim));
    testrun(touch(victim, "keep"));

    // a link within the tree as such: removed itself
    char link[PATH_MAX] = {0};
    snprintf(link, sizeof(link), "%s/link", tree);
    testrun(0 == symlink(victim, link));

    swap.name = "sub";
    swap.moved = moved;
    swap.link_to = victim;
    swap.done = false;

    testrun(ov_dir_tree_remove(tree));
    testrun(swap.done);
    swap.name = NULL;

    struct stat st = {0};
    testrun(0 != lstat(tree, &st));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/keep", victim);
    testrun(0 == stat(path, &st));
    snprintf(path, sizeof(path), "%s/a", moved);
    testrun(0 == stat(path, &st));

    testrun(ov_dir_tree_remove(base));
    testrun(0 != lstat(base, &st));

    // the path itself a link to a directory: the link only
    char other[] = "/tmp/ov_dir_swap_XXXXXX";
    testrun(mkdtemp(other));
    snprintf(victim, sizeof(victim), "%s/victim", other);
    snprintf(link, sizeof(link), "%s/link", other);
    testrun(ov_dir_tree_create(victim));
    testrun(touch(victim, "keep"));
    testrun(0 == symlink(victim, link));
    testrun(ov_dir_tree_remove(link));
    testrun(0 != lstat(link, &st));
    snprintf(path, sizeof(path), "%s/keep", victim);
    testrun(0 == stat(path, &st));
    testrun(ov_dir_tree_remove(other));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* "link/" was the directory the link points to: its contents were removed
 * (lstat and O_NOFOLLOW do not see a link before a slash) */
static int check_tree_remove_trailing_slash(void) {

    char base[] = "/tmp/ov_dir_slash_XXXXXX";
    testrun(mkdtemp(base));

    char target[PATH_MAX] = {0};
    char link[PATH_MAX] = {0};
    char arg[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    snprintf(target, sizeof(target), "%s/target", base);
    snprintf(link, sizeof(link), "%s/link", base);
    snprintf(path, sizeof(path), "%s/precious", target);

    testrun(ov_dir_tree_create(target));
    testrun(touch(target, "precious"));

    struct stat st = {0};
    const char *ends[] = {"/", "//", "///"};

    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {

        testrun(0 == symlink(target, link));
        snprintf(arg, sizeof(arg), "%s%s", link, ends[i]);
        testrun(ov_dir_tree_remove(arg));
        testrun(0 != lstat(link, &st));
        testrun(0 == stat(path, &st));
    }

    // "." or ".." at the end: refused, nothing removed
    testrun(0 == symlink(target, link));
    snprintf(arg, sizeof(arg), "%s/.", link);
    errno = 0;
    testrun(!ov_dir_tree_remove(arg));
    testrun(EINVAL == errno);
    snprintf(arg, sizeof(arg), "%s/./", link);
    testrun(!ov_dir_tree_remove(arg));
    snprintf(arg, sizeof(arg), "%s/..", target);
    errno = 0;
    testrun(!ov_dir_tree_remove(arg));
    testrun(EINVAL == errno);
    testrun(0 == stat(path, &st));
    testrun(0 == lstat(link, &st));

    // a directory with slashes at its end is removed
    snprintf(arg, sizeof(arg), "%s//", target);
    testrun(ov_dir_tree_remove(arg));
    testrun(0 != lstat(target, &st));

    testrun(!ov_dir_tree_remove(""));
    testrun(ov_dir_tree_remove(base));
    testrun(0 != lstat(base, &st));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool make_deep(const char *dir, size_t depth, bool with_files) {

    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (0 > fd)
        return false;

    for (size_t i = 0; i < depth; i++) {

        if (with_files) {
            int f = openat(fd, "file", O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
            if (0 > f) {
                close(fd);
                return false;
            }
            close(f);
        }

        if (0 != mkdirat(fd, "d", 0700)) {
            close(fd);
            return false;
        }

        int next = openat(fd, "d", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        close(fd);
        fd = next;
        if (0 > fd)
            return false;
    }

    close(fd);
    return true;
}

/* A tree deeper than descriptors may be opened: one held per level failed
 * with EMFILE */
static int check_tree_remove_deep(void) {

    char base[] = "/tmp/ov_dir_deep_XXXXXX";
    testrun(mkdtemp(base));

    char tree[PATH_MAX] = {0};
    snprintf(tree, sizeof(tree), "%s/tree", base);
    testrun(0 == mkdir(tree, 0700));

    struct rlimit old = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &old));

    // the sanitizers and the test take some: 64 more than open now
    int open_now = 0;
    for (int fd = 0; fd < 1024; fd++) {
        if (-1 != fcntl(fd, F_GETFD))
            open_now = fd + 1;
    }

    struct rlimit low = old;
    low.rlim_cur = (rlim_t)(open_now + 64);
    if ((old.rlim_cur != RLIM_INFINITY) && (low.rlim_cur > old.rlim_cur))
        low.rlim_cur = old.rlim_cur;

    size_t depth = (size_t)low.rlim_cur + 100;
    testrun(make_deep(tree, depth, true));

    testrun(0 == setrlimit(RLIMIT_NOFILE, &low));
    errno = 0;
    bool removed = ov_dir_tree_remove(tree);
    int err = errno;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &old));

    testrun_log("depth %zu, limit %llu: %s", depth,
                (unsigned long long)low.rlim_cur, strerror(err));
    testrun(removed);

    struct stat st = {0};
    testrun(0 != lstat(tree, &st));

    /* Many entries next to a directory, before and after it in the order
     * of readdir: all gone */
    testrun(0 == mkdir(tree, 0700));
    for (size_t i = 0; i < 200; i++) {
        char name[32] = {0};
        snprintf(name, sizeof(name), "f%03zu", i);
        testrun(touch(tree, name));
        if (0 == i % 50) {
            char sub[PATH_MAX] = {0};
            snprintf(sub, sizeof(sub), "%s/d%03zu", tree, i);
            testrun(0 == mkdir(sub, 0700));
            testrun(make_deep(sub, 3, true));
        }
    }
    testrun(ov_dir_tree_remove(tree));
    testrun(0 != lstat(tree, &st));

    /* A directory moved elsewhere while within it: its ".." is not the
     * one it was entered from any more. Refused (EAGAIN), nothing of the
     * other place removed. */
    char away[PATH_MAX] = {0};
    char from[PATH_MAX] = {0};
    char other[PATH_MAX] = {0};
    snprintf(away, sizeof(away), "%s/away", base);
    snprintf(from, sizeof(from), "%s/tree/a/b", base);
    snprintf(other, sizeof(other), "%s/keep", base);
    testrun(ov_dir_tree_create(from));
    testrun(touch(from, "trigger"));
    testrun(touch(base, "keep"));

    move.name = "trigger";
    move.from = from;
    move.to = away;
    move.done = false;

    errno = 0;
    testrun(!ov_dir_tree_remove(tree));
    testrun(EAGAIN == errno);
    testrun(move.done);
    move.name = NULL;

    testrun(0 == lstat(other, &st));
    testrun(0 == lstat(away, &st));

    testrun(ov_dir_tree_remove(tree));
    testrun(ov_dir_tree_remove(base));
    testrun(0 != lstat(base, &st));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A component which is no directory: false with ENOTDIR (errno was left 0) */
static int check_tree_create_not_a_directory(void) {

    char base[] = "/tmp/ov_dir_notdir_XXXXXX";
    testrun(mkdtemp(base));
    testrun(touch(base, "file"));

    char path[PATH_MAX] = {0};

    snprintf(path, sizeof(path), "%s/file", base);
    errno = 0;
    testrun(!ov_dir_tree_create(path));
    testrun(ENOTDIR == errno);

    snprintf(path, sizeof(path), "%s/file/sub", base);
    errno = 0;
    testrun(!ov_dir_tree_create(path));
    testrun(ENOTDIR == errno);

    snprintf(path, sizeof(path), "%s/file/sub/deeper", base);
    errno = 0;
    testrun(!ov_dir_tree_create(path));
    testrun(ENOTDIR == errno);

    testrun(ov_dir_tree_remove(base));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_dir", check_tree_remove_bind_mount, check_sync, check_tree_create_mode, test_ov_dir_tree_remove, test_ov_dir_tree_remove_root, test_ov_dir_tree_create,
            test_ov_dir_access_to_path, check_get_file_names,
            check_dangling_link_and_root, check_tree_remove_symlink_swap,
            check_tree_create_not_a_directory, check_tree_remove_trailing_slash,
            check_tree_remove_deep);
