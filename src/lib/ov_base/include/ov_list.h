/***
        ------------------------------------------------------------------------

        Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_list.h
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-07-02

        @ingroup        ov_base

        @brief          Definition of a standard interface for LIST
                        implementations used for openvocs.

        Supports both FIFO and LIFO functionality:

        LIFO

        * insert via ov_list_push(list, item) at end of list
        * get & remove via ov_list_pop(list) to retrive from end of list

        FIFO

        *  Insert via ov_list_insert(list, 1, item) at front of list
           (positions start at 1, position 0 is refused)
        *  get & remove via ov_list_pop(list) to retrieve from end of list

        BEWARE: Default implementation is not very performant in terms of
        FIFO operations - better use `ov_linked_list`  in that case.

        ------------------------------------------------------------------------
*/
#ifndef ov_list_h
#define ov_list_h

#include "ov_data_function.h"
#include <inttypes.h>
#include <ov_log/ov_log.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Magic byte identifying an ov_list instance. */
#define OV_LIST_MAGIC_BYTE 0xabcd

typedef struct ov_list ov_list;
typedef struct ov_list_config ov_list_config;

/*---------------------------------------------------------------------------*/

/** Configuration for creating an ov_list instance. */
struct ov_list_config {

    ov_data_function item; /**< Item lifecycle and debug callbacks. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
};

/*---------------------------------------------------------------------------*/

/**
 * Generic list interface supporting indexed, LIFO, and FIFO operations.
 *
 * Contracts of the implementations here (ov_list_create and
 * ov_vector_list_create: vector; ov_linked_list_create: linked list):
 *
 * - Threads: a list has no lock. All calls on one list MUST come from one
 *   thread at a time, the caller serialises.
 *
 * - Iteration (for_each): from position 1 to the end. The callback MAY
 *   change the list, with these results:
 *   vector: for_each goes on by position, up to the end as it is after
 *   each callback. Removing the current or an earlier item skips the item
 *   after it, inserting before the current one visits it again, pushed
 *   items are visited.
 *   linked list: the callback MAY remove the item it is called for; any
 *   other change of the list is not supported.
 *
 * - iter / next: the iterator is invalid after any change of the list.
 *
 * - Items handed out (get, for_each) belong to the list. The item free
 *   function is called by clear, free and ov_list_delete only. remove and
 *   pop hand the item to the caller; set hands the former item out through
 *   replaced, without replaced it is NOT freed.
 */
struct ov_list {

    uint16_t magic_byte; /**< Magic byte identifying ov_list (OV_LIST_MAGIC_BYTE). */
    uint16_t type;       /**< Implementation-specific list type identifier. */

    ov_list_config config; /**< Active list configuration. */

    /** Return true if the list contains no items. */
    bool (*is_empty)(const ov_list *self);

    /** Remove and free all items in the list. */
    bool (*clear)(ov_list *self);
    /** Free the list and its items; returns self on error, NULL on success. */
    ov_list *(*free)(ov_list *self);

    /** Copy all items into destination; returns destination on success, NULL otherwise. */
    ov_list *(*copy)(const ov_list *self, ov_list *destination);

    /** Return the 1-based position of item within the list, or 0 if not found. */
    size_t (*get_pos)(const ov_list *self, const void *item);

    /** Return the item at 1-based position pos, or NULL on error. */
    void *(*get)(ov_list *self, size_t pos);
    /** Replace the item at 1-based position pos, optionally returning the previous item via replaced. */
    bool (*set)(ov_list *self, size_t pos, void *item, void **replaced);

    /** Insert item at 1-based position pos, shifting subsequent items to pos + 1. */
    bool (*insert)(ov_list *self, size_t pos, void *item);
    /** Remove and return the item at 1-based position pos (NULL on error), shifting subsequent items to pos - 1. */
    void *(*remove)(ov_list *self, size_t pos);

    /** Append item to the end of the list. */
    bool (*push)(ov_list *self, void *item);
    /** Remove and return the last item in the list. */
    void *(*pop)(ov_list *self);

    /** Return the number of items in the list. */
    size_t (*count)(const ov_list *self);

    /** Invoke function for each item in the list. */
    bool (*for_each)(ov_list *self, void *data,
                     bool (*function)(void *item, void *data));

    /**
     * @return an iterator pointing at the front of the list. To be used
     * with next. Becomes invalid if list is modified.
     */
    void *(*iter)(ov_list *self);

    /**
     * @param iter an iterator retrieved with e.g. ov_llist->iter.
     * @param element receives a pointer to the element iter currently
     * points at
     * @return updated iterator
     */
    void *(*next)(ov_list *self, void *iter, void **element);

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *                        DEFAULT STRUCTURE CREATION
 *
 *      ------------------------------------------------------------------------
 */

/** Cast a generic pointer to ov_list if its magic byte matches. */
ov_list *ov_list_cast(const void *data);
/** Create a new default ov_list with the given configuration. */
ov_list *ov_list_create(ov_list_config config);

/*
 *      ------------------------------------------------------------------------
 *
 *                        DATA FUNCTIONS
 *
 *       ... used to use a ov_list within a parent container structure.
 *
 *      ------------------------------------------------------------------------
 */

/** Clear all items from an ov_list. */
bool ov_list_clear(void *data);
/** Free an ov_list and all its items. */
void *ov_list_free(void *data);
/**
 * Copy an ov_list into destination (*destination NULL: a new list). The
 * items of a given destination are freed first; a list is not copied into
 * itself. If the copy fails the destination is empty, a list created for it
 * freed and *destination NULL. Needs the copy function of the items.
 */
void *ov_list_copy(void **destination, const void *source);
/** Dump an ov_list to stream. */
bool ov_list_dump(FILE *stream, const void *data);
/** Return the standard ov_data_function callbacks for ov_list. */
ov_data_function ov_list_data_functions(void);

/*
 *      ------------------------------------------------------------------------
 *
 *                        FUNCTIONS TO INTERNAL POINTERS
 *
 *
 *      ... following functions check if the list has the respective function
 * and execute the linked function.
 *      ------------------------------------------------------------------------
 */

/** Return true if list contains no items. */
bool ov_list_is_empty(const ov_list *list);
/** Return the 1-based position of item in list, or 0 if not found. */
size_t ov_list_get_pos(const ov_list *list, void *item);
/** Return the item at 1-based position pos in list. */
void *ov_list_get(const ov_list *list, size_t pos);
/** Set the item at 1-based position pos in list, optionally returning the previous item in replaced. */
bool ov_list_set(ov_list *list, size_t pos, void *item, void **replaced);
/** Insert item at 1-based position pos in list. */
bool ov_list_insert(ov_list *list, size_t pos, void *item);
/** Remove and return the item at 1-based position pos in list. */
void *ov_list_remove(ov_list *list, size_t pos);
/** Remove and free the item at 1-based position pos in list. @return false if
 *  there is none. */
bool ov_list_delete(ov_list *list, size_t pos);

/**
 * Insert element at end of list
 */
bool ov_list_push(ov_list *list, void *item);

/**
 * Retrieve * remove element from end of list
 */
void *ov_list_pop(ov_list *list);

/** Return the number of items in list. */
size_t ov_list_count(const ov_list *list);
/** Invoke function for each item in list. */
bool ov_list_for_each(ov_list *list, void *data,
                      bool (*function)(void *item, void *data));

/******************************************************************************
 *    Implementation independent default versions of some member functions
 ******************************************************************************/

/** Initialize the magic_byte field of a list instance. */
ov_list *ov_list_set_magic_bytes(ov_list *list);

/** Table of default implementation-independent ov_list methods. */
typedef struct ov_list_default_implementations {

    /** Default list copy implementation. */
    ov_list *(*copy)(const ov_list *self, ov_list *destination);

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
} ov_list_default_implementations;

/** Return the table of default ov_list method implementations. */
ov_list_default_implementations ov_list_get_default_implementations(void);

/*
 *      ------------------------------------------------------------------------
 *
 *                        GENERIC FUNCTIONS
 *
 *       ... definition of common generic list functions
 *
 *      ------------------------------------------------------------------------
 */

/**
        Remove a item from a list, if it is included.
        This function checks if the item pointer is contained as list content.
        If so the value will be removed from the list. (first occurance only)
*/
bool ov_list_remove_if_included(ov_list *list, const void *item);

/** Enqueue item into list in FIFO order. */
bool ov_list_queue_push(ov_list *list, void *item);
/** Dequeue and return the oldest item from list in FIFO order. */
void *ov_list_queue_pop(ov_list *list);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_list_h */
