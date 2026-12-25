/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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

#include "../include/ov_teardown.h"
#include "../include/ov_string.h"
#include "../include/ov_utils.h"
#include <pthread.h>

/*----------------------------------------------------------------------------*/

typedef struct destructor_entry {

    void (*destructor)(void);
    struct destructor_entry *next;
    char *name;

} DestructorEntry;

static DestructorEntry *g_destructors = 0;

/* The list is shared by all threads which register, and the teardown. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_lock_once = PTHREAD_ONCE_INIT;

/* A fork while another thread registers must not leave the list locked in the
 * child. Nothing else is locked, nor logged, with it held: the order of the
 * fork handlers of others does not matter. */
static void lock_list(void) { pthread_mutex_lock(&g_lock); }

static void unlock_list(void) { pthread_mutex_unlock(&g_lock); }

static void lock_init(void) {

    pthread_atfork(lock_list, unlock_list, unlock_list);
}

static void lock(void) {

    pthread_once(&g_lock_once, lock_init);
    lock_list();
}

/*----------------------------------------------------------------------------*/

static DestructorEntry *destructor_entry(void (*destructor)(void),
                                         char const *name,
                                         DestructorEntry *next) {

    DestructorEntry *entry = calloc(1, sizeof(DestructorEntry));

    if (0 == entry)
        return 0;

    entry->destructor = destructor;
    entry->name = ov_string_dup(OV_OR_DEFAULT(name, "UNKNOWN"));
    entry->next = next;
    return entry;
}

/*----------------------------------------------------------------------------*/

static DestructorEntry const *find(DestructorEntry const *entry,
                                   void (*destructor)(void)) {

    for (; 0 != entry; entry = entry->next) {
        if (entry->destructor == destructor) {
            return entry;
        }
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool register_destructor(void (*destructor)(void), char const *name,
                                bool once) {

    if (0 == destructor)
        return false;

    bool registered = true;

    lock();

    if ((!once) || (0 == find(g_destructors, destructor))) {

        DestructorEntry *entry =
            destructor_entry(destructor, name, g_destructors);

        if (0 == entry) {
            registered = false;
        } else {
            g_destructors = entry;
        }
    }

    unlock_list();

    return registered;
}

/*----------------------------------------------------------------------------*/

bool ov_teardown_register(void (*destructor)(void), char const *name) {

    return register_destructor(destructor, name, true);
}

/*----------------------------------------------------------------------------*/

bool ov_teardown_register_multiple(void (*destructor)(void), char const *name) {

    return register_destructor(destructor, name, false);
}

/*----------------------------------------------------------------------------*/

bool ov_teardown(void) {

    /* Each entry is taken off the list before its destructor is called,
     * and the head is read again for each entry. So a destructor which
     * registers another one gets it called next, and its entry freed. */

    while (true) {

        lock();

        DestructorEntry *entry = g_destructors;

        if (0 != entry)
            g_destructors = entry->next;

        unlock_list();

        if (0 == entry)
            break;

        if (0 != entry->destructor) {
            ov_log_info("Destructing %s", ov_string_sanitize(entry->name));
            entry->destructor();
        }

        ov_free(entry->name);
        ov_free(entry);
    }

    return true;
}

/*----------------------------------------------------------------------------*/
