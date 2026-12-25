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
        @file           ov_dir.h

        @author         Michael Beer
        @author         Markus Töpfer

        @date           2021-02-12


        ------------------------------------------------------------------------
*/
#ifndef ov_dir_h
#define ov_dir_h

#include <stdbool.h>
#include <stddef.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Remove some directory tree with all files and subdirectories.

    NOTE this is rm -rf for some directory tree: whatever is contained is
    deleted, sockets and links as well (a link itself, not what it points
    to). It fails at mount points (errno EXDEV, not entered).

    Each directory is opened by its descriptor (O_NOFOLLOW) and its entries
    are removed relative to it: a directory within which is replaced by a
    link while it runs is never followed, the link itself is removed. Two
    descriptors are held at most, whatever the depth of the tree: an emptied
    directory is left by its "..", which has to be the directory it was
    entered from (false, errno EAGAIN, if it was moved meanwhile).

    Slashes at the end of @p path are ignored ("/" stays): "link/" removes
    the link "link", not what is within its target. A last component "." or
    ".." is refused (false, errno EINVAL). So is "/", any directory which
    is the root of its file system (its ".." is itself, e.g. the root of a
    chroot) and the root of a mount: false, errno EINVAL, nothing removed.

    A mount is told by its device, and on Linux by its number too: this is
    how a bind mount of a directory of the same file system is noticed. It
    needs Linux 5.8, or /proc. Without both, and on other systems, such a
    mount is not noticed, and what is within is removed.

    @param path     path to remove
*/
bool ov_dir_tree_remove(const char *path);

/*----------------------------------------------------------------------------*/

/**
    Ensures that path exists as a directory
    @return true if path exists when returning from function, false otherwise
            (errno ENOTDIR if path or one above it is no directory)
 */
bool ov_dir_tree_create(char const *path);

/*----------------------------------------------------------------------------*/

/**
    Check if some path is a dir and access to the dir is given
*/
bool ov_dir_access_to_path(const char *path);

/*----------------------------------------------------------------------------*/

/**
    Write the entries of a directory to disk: a file which was created, renamed
    or removed there is so after a loss of power too.

    @returns false on error. A file system which cannot do it is none.
*/
bool ov_dir_sync(const char *path);

/*----------------------------------------------------------------------------*/

/** Return the newly allocated name (without path) of the newest file in directory
 * path, or NULL. */
char *ov_dir_get_newest_file(const char *path);

/*----------------------------------------------------------------------------*/

/** Invoke cb for each file in directory path until cb returns false or iteration ends. */
bool ov_dir_for_each_file(
    const char *path,
    bool (*cb)(const char *name, size_t size, void *userdata),
    void *userdata);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_dir_h */
