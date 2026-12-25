/***

Copyright   2017        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)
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

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec_factory.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-06

     \ingroup            empty

     \brief              empty

 **/

#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>

#include "../include/ov_codec_factory.h"
#include "../include/ov_codec_amr_wb.h"
#include "../include/ov_codec_g711.h"
#include "../include/ov_codec_mp3.h"
#include "../include/ov_codec_opus.h"
#include "../include/ov_codec_pcm16_signed.h"
#include "../include/ov_codec_raw.h"
#include <ov_base/ov_error_codes.h>
#include <ov_arch/ov_arch.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <inttypes.h>
#include <limits.h>
#include <ov_log/ov_log.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_teardown.h>
#include <ov_base/ov_utils.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#endif

/*****************************************************************************
                                 Global Factory
 ****************************************************************************/

static ov_codec_factory *g_factory = 0;

/* Guards g_factory itself: Several threads might ask for the global factory
 * for the first time concurrently. */
static pthread_mutex_t g_factory_lock = PTHREAD_MUTEX_INITIALIZER;

/* Guards the lists of codecs of ALL factories: Installing codecs and looking
 * them up might happen concurrently. Factories are not used that heavily that
 * a lock for each of them would pay off.
 * If both locks are required, g_factory_lock is taken first.
 * Generators are never called with the lock held. */
static pthread_mutex_t g_entries_lock = PTHREAD_MUTEX_INITIALIZER;

static ov_codec_factory *release_global_factory(void) {

    pthread_mutex_lock(&g_factory_lock);
    ov_codec_factory *factory = g_factory;
    g_factory = 0;
    pthread_mutex_unlock(&g_factory_lock);

    return factory;
}

/*----------------------------------------------------------------------------*/

static void free_global_codec_factory(void) {

    ov_codec_factory *factory = release_global_factory();

    if (0 != factory) {
        ov_codec_factory_free(factory);
    }
}

/*----------------------------------------------------------------------------*/

static ov_codec_factory *get_global_factory(void) {

    bool created = false;

    pthread_mutex_lock(&g_factory_lock);

    if (0 == g_factory) {
        g_factory = ov_codec_factory_create_standard();
        created = (0 != g_factory);
    }

    ov_codec_factory *factory = g_factory;

    pthread_mutex_unlock(&g_factory_lock);

    if (created) {
        ov_teardown_register(free_global_codec_factory, "CODEC Factory");
    }

    return factory;
}

/******************************************************************************
 * INTERNALs
 ******************************************************************************/

typedef struct dl_handle_ref {
    void *handle;
    size_t refcount; /* protected by g_entries_lock */
} dl_handle_ref;

typedef struct plugin_codec_binding {
    ov_codec *codec;
    ov_codec *(*orig_free)(ov_codec *codec);
    dl_handle_ref *dl_ref;
    struct plugin_codec_binding *next;
} plugin_codec_binding;

static plugin_codec_binding *g_plugin_bindings = 0;

struct ov_codec_factory_struct {
    /* Ok, the factory is basically a dictionary comprised of a linked list.
     * The last element is empty for the sake of simple implementation, thus
     * The linked list ALWAYS contains at least one entry.
     * This entry must be all-zeroed out.
     * This entry denotes the head of the list.
     * Therefore, a new element will be added as head->next always.
     */
    struct ov_codec_factory_struct *next;
    char *codec_name;
    ov_codec_generator get_codec_for;
    dl_handle_ref *shared_object_handle;
    void *closing; /* used by ov_codec_factory_free only */

    /* Used in the head only: the generators of this factory which are at
     * work, without the lock. The factory is not freed under them. */
    size_t active_generators;
};

typedef struct ov_codec_factory_struct codec_entry;

/*
 * The heart of the linked list thingy and rather UN-intuitive -
 * but since its purely internal this does not matter that much...
 * Always either returns 0 or a pointer p such that
 * p->next->codec_name equals codec_name
 *
 * Entries without a name are no codecs: They just keep the handle of a
 * shared object whose codec was replaced. Codecs created from it might be
 * still around, hence it is not closed before the factory is freed.
 */
static codec_entry *find_entry(const codec_entry *list, const char *codec_name);

/******************************************************************************
 *
 *  PUBLIC FUNCTIONS
 *
 ******************************************************************************/

ov_codec_factory *ov_codec_factory_create(void) {
    ov_codec_factory *factory =
        calloc(1, sizeof(struct ov_codec_factory_struct));

    return factory;
}

/*---------------------------------------------------------------------------*/

static bool has_codec(ov_codec_factory const *factory, char const *name) {
    return 0 != find_entry(factory, name);
}

/*---------------------------------------------------------------------------*/

ov_codec_factory *ov_codec_factory_create_standard(void) {
    ov_codec_factory *factory = ov_codec_factory_create();

    if (0 == factory) {
        return 0;
    }

    /* The install functions return the generator they replaced - which is
     * 0 on success as well as on failure in here. Hence look them up. */

    ov_codec_raw_install(factory);
    ov_codec_pcm16_signed_install(factory);
    ov_codec_opus_install(factory);
    ov_codec_g711_install(factory);
    ov_codec_amr_wb_install(factory);
    ov_codec_mp3_install(factory);

    if (has_codec(factory, ov_codec_raw_id()) &&
        has_codec(factory, ov_codec_pcm16_signed_id()) &&
        has_codec(factory, ov_codec_opus_id()) &&
        has_codec(factory, ov_codec_g711_id()) &&
        has_codec(factory, ov_codec_amr_wb_id()) &&
        has_codec(factory, ov_codec_mp3_id())) {
        return factory;
    }

    return ov_codec_factory_free(factory);
}

/*----------------------------------------------------------------------------*/

/* Read by the tests only */
__attribute__((unused)) static _Atomic size_t open_dls = 0;

/* Signalled whenever no generator of some factory is at work any more.
 * The generators are counted for each factory (in its head): who frees a
 * factory waits for the generators of that one only. */
static pthread_cond_t g_generators_cond = PTHREAD_COND_INITIALIZER;

static void *close_dl_handle(void *handle) {

    if (0 == handle) {
        return 0;
    }

    if (0 == dlclose(handle)) {
        --open_dls;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* The ACLs of macOS are in addition to the mode, which does not show them (on
 * Linux the mode of the group is the most any entry of an ACL allows): whether
 * one of them lets somebody else than root and this user change the file or the
 * directory fd. One which cannot be read is taken for such a one. */
static bool acl_allows_others(int fd) {

#if defined(__APPLE__)

    // (for a directory: to add, to rename and to remove files)
    static const acl_perm_t changes[] = {
        ACL_WRITE_DATA,   ACL_APPEND_DATA,    ACL_DELETE,
        ACL_DELETE_CHILD, ACL_WRITE_SECURITY, ACL_CHANGE_OWNER};

    errno = 0;
    acl_t acl = acl_get_fd(fd);
    if (0 == acl) {
        return (ENOENT != errno) && (ENOTSUP != errno);
    }

    bool others = false;
    acl_entry_t entry = 0;

    // 0 for an entry, -1 after the last one
    for (int which = ACL_FIRST_ENTRY;
         (!others) && (0 == acl_get_entry(acl, which, &entry));
         which = ACL_NEXT_ENTRY) {

        acl_tag_t tag = ACL_UNDEFINED_TAG;
        acl_permset_t perms = 0;

        if ((0 != acl_get_tag_type(entry, &tag)) ||
            (0 != acl_get_permset(entry, &perms))) {
            others = true;
            break;
        }

        bool change = false;
        for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i) {
            change = change || (0 != acl_get_perm_np(perms, changes[i]));
        }

        if ((ACL_EXTENDED_DENY == tag) || (!change)) {
            continue;
        }

        // a group is never one of this user alone
        uid_t id = 0;
        int type = -1;
        guid_t *who = acl_get_qualifier(entry);

        others = (0 == who) || (0 != mbr_uuid_to_id(who->g_guid, &id, &type)) ||
                 (ID_TYPE_UID != type) || ((0 != id) && (geteuid() != id));

        if (0 != who) {
            acl_free(who);
        }
    }

    acl_free(acl);
    return others;

#else

    UNUSED(fd);
    return false;

#endif
}

/*----------------------------------------------------------------------------*/

/* A plugin runs with all rights of the process: Load only regular files
 * which nobody but root or the user of the process can change. */
static bool plugin_file_is_trusted(struct stat const *st) {

    if ((0 == st) || (!S_ISREG(st->st_mode))) {
        return false;
    }

    if (0 != (st->st_mode & (S_IWGRP | S_IWOTH))) {
        return false;
    }

    return (0 == st->st_uid) || (geteuid() == st->st_uid);
}

/*----------------------------------------------------------------------------*/

/* Whether nobody but root and the effective user can change which file path
 * names: each directory from the one of the file up to / is owned by one of
 * them and not group- or world-writable. Without /proc the plugin is loaded
 * by its path after its check: whoever may write to one of the directories
 * could rename another file into place in between.
 *
 * The directories checked are the ones of the path without links
 * (realpath), written to resolved (PATH_MAX): that path is the one to be
 * loaded. Loading path itself would follow its links again, a link in a
 * directory others may write to could be swapped in between. */
static bool plugin_path_resolve_trusted(char const *path, char *resolved) {

    if ((0 == path) || (0 == resolved) || (0 == realpath(path, resolved))) {
        return false;
    }

    char dirs[PATH_MAX] = {0};
    memcpy(dirs, resolved, sizeof(dirs));
    dirs[PATH_MAX - 1] = 0;

    char *slash = strrchr(dirs, '/');

    while (0 != slash) {

        // the directory of this part, "/" for the root
        if (slash == dirs) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }

        struct stat st = {0};
        if ((0 != lstat(dirs, &st)) || (!S_ISDIR(st.st_mode)) ||
            (0 != (st.st_mode & (S_IWGRP | S_IWOTH))) ||
            ((0 != st.st_uid) && (geteuid() != st.st_uid))) {
            return false;
        }

#if defined(__APPLE__)
        const int fd = open(dirs, O_RDONLY | O_DIRECTORY | O_CLOEXEC |
                                      O_NOFOLLOW);
        const bool others = (0 > fd) || acl_allows_others(fd);
        if (0 <= fd) {
            close(fd);
        }
        if (others) {
            return false;
        }
#endif

        if (0 == strcmp(dirs, "/")) {
            break;
        }

        slash = strrchr(dirs, '/');
    }

    return true;
}

/* Read by the tests only */
__attribute__((unused)) static bool plugin_dirs_are_trusted(char const *path) {

    char resolved[PATH_MAX] = {0};
    return plugin_path_resolve_trusted(path, resolved);
}

/*----------------------------------------------------------------------------*/

/* The file at path (not following a link) is the one of st */
static bool same_file_at(char const *path, struct stat const *st) {

    struct stat now = {0};
    return (0 == lstat(path, &now)) && S_ISREG(now.st_mode) &&
           (now.st_dev == st->st_dev) && (now.st_ino == st->st_ino);
}

/* Without /proc: the path without links, whose directories were checked, is
 * loaded. Device and inode at it are compared to the ones of the file
 * checked (st, of fstat) before dlopen - no constructor of another file is
 * run if it was swapped before - and after it. */
static void *dlopen_checked_path(char const *resolved, struct stat const *st) {

    if (!same_file_at(resolved, st)) {
        ov_log_error("plugin %s changed after it was checked", resolved);
        return 0;
    }

    void *handle = dlopen(resolved, RTLD_NOW);

    if ((0 != handle) && !same_file_at(resolved, st)) {
        dlclose(handle);
        ov_log_error("plugin %s changed while it was loaded", resolved);
        return 0;
    }

    return handle;
}

/*----------------------------------------------------------------------------*/

/* dlopen takes a library for loaded already if one of the same name is: a
 * name /proc/self/fd/N reused for another plugin would give the one loaded
 * with it before. Hence each plugin is named by a descriptor (a copy of fd)
 * whose number was not used for this before - or, once all numbers up to the
 * limit of descriptors were, one whose name no library is loaded by any more
 * (its plugin was closed). */
static pthread_mutex_t g_fd_name_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_fd_name_next = 0;

/* A number used before, free again. Called with g_fd_name_lock held.
 * @return the copy of fd, -1 if there is none */
static int reused_fd_name(int fd, char *name, size_t size) {

    int candidate = 0;

    while (candidate < g_fd_name_next) {

        const int copy = fcntl(fd, F_DUPFD_CLOEXEC, candidate);
        if (0 > copy) {
            return -1;
        }

        /* Closed, the name is matched against the loaded libraries only:
         * there is no file of that name to be opened */
        snprintf(name, size, "/proc/self/fd/%d", copy);
        close(copy);

        void *loaded = dlopen(name, RTLD_LAZY | RTLD_NOLOAD);
        if (0 != loaded) {
            dlclose(loaded);
            candidate = copy + 1;
            continue;
        }

        const int named = fcntl(fd, F_DUPFD_CLOEXEC, copy);
        if (named == copy) {
            return named;
        }

        // taken by another thread meanwhile: that number again later
        if (0 <= named) {
            close(named);
        }
        candidate = copy + 1;
    }

    return -1;
}

/* @return the copy, to be closed after dlopen, -1 if there is no /proc,
 * -2 if no such number is left */
static int unique_fd_name(int fd, char *name, size_t size) {

    if (0 != access("/proc/self/fd", F_OK)) {
        return -1;
    }

    pthread_mutex_lock(&g_fd_name_lock);

    int named = fcntl(fd, F_DUPFD_CLOEXEC, g_fd_name_next);
    if (0 <= named) {
        g_fd_name_next = named + 1;
    } else {
        named = reused_fd_name(fd, name, size);
    }

    pthread_mutex_unlock(&g_fd_name_lock);

    if (0 > named) {
        return -2;
    }

    snprintf(name, size, "/proc/self/fd/%d", named);
    return named;
}

/*----------------------------------------------------------------------------*/

/* Why the plugin at path is not loaded */
static void set_refused(ov_result *res, char const *path, char const *reason) {

    char message[PATH_MAX + 512] = {0};
    snprintf(message, sizeof(message),
             "Shared object %.*s could not be opened: %.400s", PATH_MAX, path,
             reason);
    ov_result_set(res, OV_ERROR_BAD_ARG, message);
}

/*----------------------------------------------------------------------------*/

/* @param res   set if 0 is returned */
static dl_handle_ref *open_dl_handle(char const *path, ov_result *res) {
    void *handle = 0;
    char const *reason = 0;
    char errbuf[128] = {0};

    if (0 == path) {
        ov_result_set(res, OV_ERROR_BAD_ARG,
                      "Shared object could not be opened: no path");
        return 0;
    }

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) {
        set_refused(res, path, ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return 0;
    }

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || (!plugin_file_is_trusted(&st)) ||
        acl_allows_others(fd)) {
        close(fd);
        set_refused(res, path,
                    "it is no regular file of root or this user which nobody "
                    "else may write to");
        return 0;
    }

    /* Load the very file just checked: Where the open descriptor can be
     * named (Linux /proc), a swap of the file under path after the check
     * cannot slip in another one. The descriptor stays open until dlopen
     * returns. Without /proc (e.g. macOS) the path without links is
     * loaded, if it is still the file checked. */
    char fd_path[64] = {0};
    const int named = unique_fd_name(fd, fd_path, sizeof(fd_path));

    if (-2 == named) {
        close(fd);
        set_refused(res, path, "no file descriptor left");
        return 0;
    }

    (void)dlerror(); // the one of a call before

    char resolved[PATH_MAX] = {0};

    if (0 <= named) {
        handle = dlopen(fd_path, RTLD_NOW);
        reason = (0 == handle) ? dlerror() : 0;
        close(named);
    } else if (plugin_path_resolve_trusted(path, resolved)) {
        handle = dlopen_checked_path(resolved, &st);
        reason = (0 == handle) ? dlerror() : 0;
        if ((0 == handle) && (0 == reason)) {
            reason = "it was changed meanwhile";
        }
    } else {
        reason = "a directory of it may be changed by others than root and "
                 "this user";
        ov_log_error("plugin %s not loaded: a directory of it may be changed "
                     "by others than root and this user",
                     path);
    }

    /* (before anything else: the text of dlerror is the one of this thread
     * until its next call) */
    if (0 == handle) {
        set_refused(res, path, (0 != reason) ? reason : "unknown reason");
        close(fd);
        return 0;
    }

    close(fd);

    ++open_dls;

    dl_handle_ref *ref = calloc(1, sizeof(dl_handle_ref));
    if (0 == ref) {
        close_dl_handle(handle);
        set_refused(res, path, "out of memory");
        return 0;
    }

    ref->handle = handle;
    ref->refcount = 1;
    return ref;
}

/*----------------------------------------------------------------------------*/

/* Must be called with g_entries_lock held. Returns raw dlopen handle to pass
 * to close_dl_handle() outside the lock once the last reference drops. */
static void *release_dl_ref_locked(dl_handle_ref *ref) {

    if (0 == ref) {
        return 0;
    }

    if (ref->refcount > 0) {
        --ref->refcount;
    }

    if (0 == ref->refcount) {
        void *handle = ref->handle;
        free(ref);
        return handle;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static ov_codec *plugin_codec_free_trampoline(ov_codec *codec) {

    if (0 == codec) {
        return 0;
    }

    ov_codec *(*orig_free)(ov_codec *) = 0;
    dl_handle_ref *dl_ref = 0;
    plugin_codec_binding *found = 0;

    pthread_mutex_lock(&g_entries_lock);
    plugin_codec_binding **pp = &g_plugin_bindings;
    while (0 != *pp) {
        if ((*pp)->codec == codec) {
            found = *pp;
            *pp = found->next;
            found->next = 0;
            orig_free = found->orig_free;
            dl_ref = found->dl_ref;
            break;
        }
        pp = &(*pp)->next;
    }
    pthread_mutex_unlock(&g_entries_lock);

    ov_codec *rem = (0 != orig_free) ? orig_free(codec) : 0;

    if (0 != rem) {
        /* Codec refused to free; restore binding so the SO stays mapped. */
        if (0 != found) {
            pthread_mutex_lock(&g_entries_lock);
            found->next = g_plugin_bindings;
            g_plugin_bindings = found;
            pthread_mutex_unlock(&g_entries_lock);
        }
        return rem;
    }

    free(found);

    void *to_close = 0;
    if (0 != dl_ref) {
        pthread_mutex_lock(&g_entries_lock);
        to_close = release_dl_ref_locked(dl_ref);
        pthread_mutex_unlock(&g_entries_lock);
        close_dl_handle(to_close);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* Codecs which were made, were not handed out and refused their free: nobody
 * has them, they are lost. Counted for ov_codec_factory_refused_codecs, of
 * all factories (a factory may be gone when somebody asks).
 * Guarded by g_entries_lock. */
static size_t g_refused_codecs = 0;

size_t ov_codec_factory_refused_codecs(void) {

    pthread_mutex_lock(&g_entries_lock);
    size_t refused = g_refused_codecs;
    pthread_mutex_unlock(&g_entries_lock);

    return refused;
}

/*----------------------------------------------------------------------------*/

/* The generators this thread is in, the innermost first: a generator might
 * get a codec of another factory. Each thread has its own list, its entries
 * are on the stack of ov_codec_factory_get_codec. */
typedef struct generator_call {
    ov_codec_factory const *factory;
    struct generator_call *outer;
} generator_call;

static _Thread_local generator_call *t_generator_calls = 0;

static bool in_generator_of(ov_codec_factory const *factory) {

    for (generator_call *call = t_generator_calls; 0 != call;
         call = call->outer) {

        if (factory == call->factory) {
            return true;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

ov_codec_factory *ov_codec_factory_free(ov_codec_factory *factory) {

    /* Who frees a factory waits for its generators at work. A generator
     * which frees its own factory waited for itself, forever: this free
     * is refused, the factory stays as it is. */

    if (0 == factory) {
        pthread_mutex_lock(&g_factory_lock);
        factory = g_factory;

        if ((0 != factory) && in_generator_of(factory)) {
            pthread_mutex_unlock(&g_factory_lock);
            return factory;
        }

        g_factory = 0;
        pthread_mutex_lock(&g_entries_lock);
        pthread_mutex_unlock(&g_factory_lock);
    } else {

        if (in_generator_of(factory)) {
            return factory;
        }

        pthread_mutex_lock(&g_entries_lock);
    }

    if (0 == factory) {
        pthread_mutex_unlock(&g_entries_lock);
        return 0;
    }

    /* Wait for any in-flight generator calls to finish before retiring entries */
    while (factory->active_generators > 0) {
        pthread_cond_wait(&g_generators_cond, &g_entries_lock);
    }

    /* The handles whose last reference is gone are closed without the lock.
     * They stay in their entries until then: no memory is needed for it. */
    codec_entry *to_close = 0;
    codec_entry *entry = factory;

    while (0 != entry) {

        codec_entry *next = entry->next;

        entry->codec_name = ov_free(entry->codec_name);
        entry->closing = release_dl_ref_locked(entry->shared_object_handle);
        entry->shared_object_handle = 0;

        if (0 != entry->closing) {
            entry->next = to_close;
            to_close = entry;
        } else {
            free(entry);
        }

        entry = next;
    }

    pthread_mutex_unlock(&g_entries_lock);

    while (0 != to_close) {
        codec_entry *next = to_close->next;
        close_dl_handle(to_close->closing);
        free(to_close);
        to_close = next;
    }

    return 0;
}

/*---------------------------------------------------------------------------*/

/**
 * Prepends a new entry.
 * @return pointer p such that p->next is the new entry, 0 in case of error
 */
static codec_entry *new_entry(ov_codec_factory *factory,
                              char const *codec_name) {

    codec_entry *entry = calloc(1, sizeof(codec_entry));

    if (0 == entry) {
        return 0;
    }

    if (0 != codec_name) {

        entry->codec_name = ov_string_dup(codec_name);

        if (0 == entry->codec_name) {
            free(entry);
            return 0;
        }
    }

    entry->next = factory->next;
    factory->next = entry;

    return factory;
}

/*----------------------------------------------------------------------------*/

static bool codec_factory_install_codec(ov_codec_factory *factory,
                                        const char *codec_name,
                                        ov_codec_generator generate_codec,
                                        dl_handle_ref *dlhandle,
                                        ov_codec_generator *old_generator) {

    if (0 != old_generator) {
        *old_generator = 0;
    }

    if ((0 == codec_name) || (0 == generate_codec)) {
        return false;
    }

    if (0 == factory) {
        (void)get_global_factory();
        pthread_mutex_lock(&g_factory_lock);
        factory = g_factory;
        pthread_mutex_lock(&g_entries_lock);
        pthread_mutex_unlock(&g_factory_lock);
    } else {
        pthread_mutex_lock(&g_entries_lock);
    }

    if (0 == factory) {
        pthread_mutex_unlock(&g_entries_lock);
        return false;
    }

    codec_entry *entry = find_entry(factory, codec_name);

    entry = OV_OR_DEFAULT(entry, new_entry(factory, codec_name));

    if (0 == entry) {
        pthread_mutex_unlock(&g_entries_lock);
        return false;
    }

    codec_entry *codec = entry->next;

    ov_codec_generator old = codec->get_codec_for;
    dl_handle_ref *old_handle = codec->shared_object_handle;

    codec->get_codec_for = generate_codec;
    codec->shared_object_handle = dlhandle;

    /* Drop the factory's reference on the replaced SO; if live codecs still
     * reference it via plugin_codec_binding, dlclose() is deferred until the
     * last live codec is freed. */
    void *to_close = release_dl_ref_locked(old_handle);

    pthread_mutex_unlock(&g_entries_lock);

    close_dl_handle(to_close);

    /* The generator of a shared object is not handed out: the factory
     * gave up its reference above, so its code is unloaded now or with the
     * last codec made by it, and the pointer is not to be called. */
    if (0 != old_generator) {
        *old_generator = (0 == old_handle) ? old : 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_codec_generator
ov_codec_factory_install_codec(ov_codec_factory *factory,
                               const char *codec_name,
                               ov_codec_generator generate_codec) {
    ov_codec_generator old_gen = 0;
    codec_factory_install_codec(factory, codec_name, generate_codec, 0,
                                &old_gen);
    return old_gen;
}

/*---------------------------------------------------------------------------*/

ov_codec *ov_codec_factory_get_codec(ov_codec_factory *factory,
                                     const char *codec_name, uint32_t ssid,
                                     const ov_value *parameters) {
    if (0 == codec_name)
        goto error;

    if (0 == factory) {
        /* Lazily initialize g_factory outside g_entries_lock, then re-read
         * g_factory under g_factory_lock -> g_entries_lock lock chaining so
         * concurrent ov_codec_factory_free(NULL) cannot UAF or dlclose(). */
        (void)get_global_factory();
        pthread_mutex_lock(&g_factory_lock);
        factory = g_factory;
        pthread_mutex_lock(&g_entries_lock);
        pthread_mutex_unlock(&g_factory_lock);
    } else {
        pthread_mutex_lock(&g_entries_lock);
    }

    if (0 == factory) {
        pthread_mutex_unlock(&g_entries_lock);
        goto error;
    }

    ov_codec_generator generator = 0;
    dl_handle_ref *dl_ref = 0;
    codec_entry *entry = find_entry(factory, codec_name);

    if ((0 != entry) && (0 != entry->next)) {
        generator = entry->next->get_codec_for;
        dl_ref = entry->next->shared_object_handle;
    }

    if (0 != generator) {
        ++factory->active_generators;
        if (0 != dl_ref) {
            ++dl_ref->refcount;
        }
    }

    pthread_mutex_unlock(&g_entries_lock);

    ov_codec *codec = 0;
    void *to_close = 0;

    /* The free of a codec may refuse. A codec we do not hand out is not
     * handed out then either: without resampler it took our PCM as if it
     * had its own sample rate, without binding its code was unloaded
     * under it. It is still there however, hence its shared object keeps
     * the reference taken for it. */
    bool still_there = false;

    if (0 != generator) {

        // known to ov_codec_factory_free of this thread
        generator_call call = {
            .factory = factory,
            .outer = t_generator_calls,
        };

        t_generator_calls = &call;
        codec = generator(ssid, parameters);
        t_generator_calls = call.outer;

        if ((0 != codec) && (!ov_codec_enable_resampling(codec))) {

            /* Without resampling, the codec would take our PCM as if it had
             * its own sample rate */
            still_there = (0 != ov_codec_free(codec));
            codec = 0;
        }

        if ((0 != codec) && (0 != dl_ref)) {
            plugin_codec_binding *binding =
                calloc(1, sizeof(plugin_codec_binding));
            if (0 == binding) {
                still_there = (0 != ov_codec_free(codec));
                codec = 0;
            } else {
                binding->codec = codec;
                binding->orig_free = codec->free;
                binding->dl_ref = dl_ref;
                codec->free = plugin_codec_free_trampoline;

                pthread_mutex_lock(&g_entries_lock);
                binding->next = g_plugin_bindings;
                g_plugin_bindings = binding;
                /* Ownership of dl_ref transferred to binding */
                dl_ref = 0;
                if (factory->active_generators > 0) {
                    --factory->active_generators;
                }
                if (0 == factory->active_generators) {
                    pthread_cond_broadcast(&g_generators_cond);
                }
                pthread_mutex_unlock(&g_entries_lock);
                return codec;
            }
        }

        pthread_mutex_lock(&g_entries_lock);
        if (still_there) {
            ++g_refused_codecs;
        }
        if ((0 != dl_ref) && (!still_there)) {
            to_close = release_dl_ref_locked(dl_ref);
        }
        if (factory->active_generators > 0) {
            --factory->active_generators;
        }
        if (0 == factory->active_generators) {
            pthread_cond_broadcast(&g_generators_cond);
        }
        pthread_mutex_unlock(&g_entries_lock);

        close_dl_handle(to_close);
    }

    return codec;

error:

    return 0;
}

/******************************************************************************
 * INTERNAL FUNCTIONS
 ******************************************************************************/

static codec_entry *find_entry(const codec_entry *list,
                               const char *codec_name) {
    if ((0 == list) || (0 == codec_name))
        goto error;

    codec_entry *c = (codec_entry *)list;

    OV_ASSERT(0 != c);

    while (0 != c->next) {
        OV_ASSERT(0 != c->next);

        if ((0 != c->next->codec_name) &&
            (0 == strcmp(codec_name, c->next->codec_name))) {
            OV_ASSERT(0 != c->next);

            return c;
        }

        c = c->next;
    }

    OV_ASSERT(0 == c->next);

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

ov_codec *ov_codec_factory_get_codec_from_value(ov_codec_factory *factory,
                                               const ov_value *json,
                                               uint32_t ssid) {
    if (0 == json)
        goto error;

    char const *codec_type;
    codec_type = ov_value_get_string(ov_value_pointer_get(json, "/" OV_KEY_CODEC));

    if (0 == codec_type) {
        goto error;
    }

    return ov_codec_factory_get_codec(factory, codec_type, ssid, json);

error:

    return 0;
}

/*****************************************************************************
                             SHARED OBJECT SUPPORT
 ****************************************************************************/

static bool install_codec(
    ov_codec_factory *self, dl_handle_ref *dlhandle, char const *(*id_func)(void),
    ov_codec *(*create_func)(uint32_t ssid, const ov_value *parameters),
    ov_result *res) {
    if (0 == id_func) {
        ov_result_set(res, OV_ERROR_CODE_NOT_IMPLEMENTED,
                      "Shared object does not provide a " OV_CODEC_ID_FUNCNAME);
        return false;

    } else if (0 == create_func) {
        ov_result_set(res, OV_ERROR_CODE_NOT_IMPLEMENTED,
                      "Shared object does not provide "
                      "a " OV_CODEC_CREATE_FUNCNAME);
        return false;

    } else if (codec_factory_install_codec(self, id_func(), create_func,
                                           dlhandle, 0)) {
        ov_result_set(res, OV_ERROR_NOERROR, 0);
        return true;
    } else {
        ov_result_set(res, OV_ERROR_INTERNAL_SERVER,
                      "Could not install codec from SO");
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* Whether the ov_codec the plugin was built with is one known here, before
 * anything else of the plugin is called.
 *
 * @param version_func  0 if the plugin has none: it was built with openvocs
 *                      up to 4.7.0. Its ov_codec ends with get_channels, there
 *                      is memory of somebody else where `reserved` is now. A
 *                      member which gets a meaning there later must not be
 *                      looked at for such a plugin. */
static bool plugin_version_is_supported(uint32_t (*version_func)(void),
                                        ov_result *res) {

    if (0 == version_func) {
        ov_log_debug("Codec plugin without " OV_CODEC_VERSION_FUNCNAME
                     ": taken as one of openvocs up to 4.7.0");
        return true;
    }

    const uint32_t version = version_func();

    if (OV_CODEC_PLUGIN_VERSION == version) {
        return true;
    }

    char message[200] = {0};
    snprintf(message, sizeof(message),
             "Codec plugin has the version %" PRIu32
             " of the plugin interface, supported is %d: it has to be built "
             "for this release of openvocs",
             version, OV_CODEC_PLUGIN_VERSION);
    ov_result_set(res, OV_ERROR_CODE_NOT_IMPLEMENTED, message);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool install_codec_from_handle(ov_codec_factory *self,
                                      dl_handle_ref *ref, ov_result *res) {

    if ((0 == ref) || (0 == ref->handle)) {
        ov_result_set(res, OV_ERROR_BAD_ARG,
                      "Shared object could not be opened");
        return false;
    }

    return plugin_version_is_supported(
               dlsym(ref->handle, OV_CODEC_VERSION_FUNCNAME), res) &&
           install_codec(self, ref, dlsym(ref->handle, OV_CODEC_ID_FUNCNAME),
                         dlsym(ref->handle, OV_CODEC_CREATE_FUNCNAME), res);
}

/*----------------------------------------------------------------------------*/

bool ov_codec_factory_install_codec_from_so(ov_codec_factory *self,
                                            char const *so_path,
                                            ov_result *res) {
    dl_handle_ref *ref = open_dl_handle(so_path, res);

    if (0 == ref) {
        return false; // res tells why
    }

    if (install_codec_from_handle(self, ref, res)) {
        return true;
    }

    close_dl_handle(ref->handle);
    free(ref);
    return false;
}

/*----------------------------------------------------------------------------*/

/* nftw() does not hand any user data over to its callback, hence the
 * arguments are global - the lock keeps concurrent callers apart */
static pthread_mutex_t so_dir_loader_lock = PTHREAD_MUTEX_INITIALIZER;

static struct so_dir_loader_args_struct {
    size_t so_counter;
    ov_codec_factory *factory;

} so_dir_loader_args;

/*----------------------------------------------------------------------------*/

static bool has_suffix(char const *path, char const *suffix) {

    const size_t len = strlen(path);
    const size_t suffix_len = strlen(suffix);

    return (len > suffix_len) && (0 == strcmp(path + len - suffix_len, suffix));
}

/*----------------------------------------------------------------------------*/

/* ".so", and on macOS (where a plugin is built as .dylib as well) also
 * ".dylib" */
static bool is_shared_object(char const *path) {

#if defined(__APPLE__)
    if (has_suffix(path, ".dylib")) {
        return true;
    }
#endif

    return has_suffix(path, ".so");
}

/*----------------------------------------------------------------------------*/

static int so_dir_loader(const char *fpath, const struct stat *sb, int typeflag,
                         struct FTW *ftwbuf) {
    UNUSED(sb);
    UNUSED(ftwbuf);

    ov_result res = {0};

    /* Only shared objects - we do not want to dlopen() arbitrary files */

    if ((FTW_F == typeflag) && (0 != fpath) && is_shared_object(fpath)) {
        if (ov_codec_factory_install_codec_from_so(so_dir_loader_args.factory,
                                                   fpath, &res)) {
            ++so_dir_loader_args.so_counter;

        } else {

            // the caller gets their number only
            char const *reason = ov_result_get_message(res);
            ov_log_warning("%s is not installed as a codec: %s", fpath,
                           (0 != reason) ? reason : "unknown reason");
        }

        ov_result_clear(&res);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_codec_factory_install_codec_from_so_dir(ov_codec_factory *self,
                                                   char const *so_path,
                                                   ov_result *res) {

    if (0 == so_path) {
        ov_result_set(res, OV_ERROR_BAD_ARG,
                      "Cannot load from dir: Not a valid path");
        return -1;
    }

    pthread_mutex_lock(&so_dir_loader_lock);

    so_dir_loader_args = (struct so_dir_loader_args_struct){
        .so_counter = 0,
        .factory = self,
    };

    int walked = nftw(so_path, so_dir_loader, 10, FTW_PHYS);
    ssize_t loaded = (ssize_t)so_dir_loader_args.so_counter;

    so_dir_loader_args.factory = 0;

    pthread_mutex_unlock(&so_dir_loader_lock);

    if (0 != walked) {
        ov_result_set(res, OV_ERROR_BAD_ARG,
                      "Cannot load from dir: Could not walk the directory");
        return -1;
    }

    return loaded;
}

/*----------------------------------------------------------------------------*/
