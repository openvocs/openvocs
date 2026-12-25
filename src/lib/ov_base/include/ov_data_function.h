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

        This file is part of the openvocs project. http://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_data_function.h
        @author         Markus Toepfer

        @date           2018-03-23

        @ingroup        ov_base

        @brief          Definition of standard functions for operations on
                        "unspecific" data structures at a void pointer.

                        These functions are the abstract function set to be
                        implemented by data structures, which shall be handled
                        in some kind of ov_* data container.

                                e.g. @see ov_data
                                e.g. @see ov_list
                                e.g. @see ov_vector

        ------------------------------------------------------------------------
*/
#ifndef ov_data_function_h
#define ov_data_function_h

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/time.h>
#include <time.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

typedef struct ov_data_function ov_data_function;

/** Function pointer type to clear the contents of a data structure. */
typedef bool (*OV_DATA_CLEAR)(void *source);
/** Function pointer type to free a data structure and return NULL on success. */
typedef void *(*OV_DATA_FREE)(void *source);
/** Function pointer type to copy a data structure into destination. */
typedef void *(*OV_DATA_COPY)(void **destination, const void *source);
/** Function pointer type to dump a data structure to a FILE stream. */
typedef bool (*OV_DATA_DUMP)(FILE *stream, const void *source);

/*
 *      ------------------------------------------------------------------------
 *
 *                        FUNCTION STRUCTURE DEFINITION
 *
 *      ------------------------------------------------------------------------
 *
 *      ov_data_functions are used as interface for functions
 *      related to handle some kind of "undefined" void data structure,
 *      within some kind of data structure container.
 *
 *      @note create is not a standard function (MAY use parameter init)
 *      @note clear MUST clear and reinit a structure to default
 *      @note copy  MUST create, or fill the structure destination.
 *      @note free  MUST free the structure and set the pointer to NULL
 */

/** Table of standard lifecycle and debug callbacks for generic data containers. */
struct ov_data_function {

    OV_DATA_FREE free;   /**< Free struct and its content. */
    OV_DATA_CLEAR clear; /**< Clear content of a struct. */
    OV_DATA_COPY copy;   /**< Copy a struct including its content. */
    OV_DATA_DUMP dump;   /**< Dump a struct to a stream (e.g. for debugging). */

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *      STANDARD FUNCTIONS
 *
 *      Functions defined in this block SHOULD be used for structure
 *      related functionality e.g.
 *
 *              create  a structure (allocate and initialize)
 *              destroy a structure and terminate all of it's content
 *              copy    a structure including all of it's content
 *
 *      ------------------------------------------------------------------------
 */

/**
        Allocate a default empty ov_data_function structure.
*/
ov_data_function *ov_data_function_create(void);

/*----------------------------------------------------------------------------*/

/**
        Clear a ov_data_function structure.
*/
bool ov_data_function_clear(ov_data_function *func);

/*----------------------------------------------------------------------------*/

/**
        Terminate a ov_data_function structure.
*/
ov_data_function *ov_data_function_free(ov_data_function *func);

/*----------------------------------------------------------------------------*/

/**
        Copy a ov_data_function structure.
*/
ov_data_function *ov_data_function_copy(ov_data_function **destination,
                                        const ov_data_function *source);

/*----------------------------------------------------------------------------*/

/**
        Dump a ov_data_function structure.
*/
bool ov_data_function_dump(FILE *stream, const ov_data_function *func);

/*
 *      ------------------------------------------------------------------------
 *
 *      EXAMPLE FUNCTION IMPLEMENTATIONS (string based)
 *
 *      ------------------------------------------------------------------------
 */

/** Make a C string empty: its first byte is set to 0, the others stay. Not for
 * a secret, use OPENSSL_cleanse or the like. */
bool ov_data_string_clear(void *string);
/** Free a heap-allocated C string. */
void *ov_data_string_free(void *string);
/** Duplicate a C string into destination. */
void *ov_data_string_copy(void **destination, const void *string);
/** Dump a C string to stream. */
bool ov_data_string_dump(FILE *stream, const void *string);

/** Return the standard ov_data_function callbacks for C strings. */
ov_data_function ov_data_string_data_functions(void);
/** Verify that functions matches the standard C string data functions. */
bool ov_data_string_data_functions_are_valid(const ov_data_function *functions);

/*
 *      ------------------------------------------------------------------------
 *
 *      EXAMPLE IMPLEMENTATIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Reset an int64_t pointed to by number to 0. */
bool ov_data_int64_clear(void *number);
/** Free a heap-allocated int64_t. */
void *ov_data_int64_free(void *number);
/** Copy an int64_t pointed to by number into destination. */
void *ov_data_int64_copy(void **destination, const void *number);
/** Dump an int64_t pointed to by number to stream. */
bool ov_data_int64_dump(FILE *stream, const void *number);
/** Return the standard ov_data_function callbacks for heap-allocated int64_t values. */
ov_data_function ov_data_int64_data_functions(void);

/** Copy an int64_t value stored directly in a pointer into destination. */
void *ov_data_int64_direct_copy(void **destination, const void *number);
/** Dump an int64_t value stored directly in a pointer to stream. */
bool ov_data_int64_direct_dump(FILE *stream, const void *number);

/** Free a heap-allocated uint64_t. */
void *ov_data_uint64_free(void *data);
/** Reset a uint64_t pointed to by number to 0. */
bool ov_data_uint64_clear(void *number);
/** Copy a uint64_t pointed to by number into destination. */
void *ov_data_uint64_copy(void **destination, const void *number);
/** Dump a uint64_t pointed to by number to stream. */
bool ov_data_uint64_dump(FILE *stream, const void *number);
/** Return the standard ov_data_function callbacks for heap-allocated uint64_t values. */
ov_data_function ov_data_uint64_data_functions(void);

/** Free a heap-allocated struct timeval. */
void *ov_data_timeval_free(void *data);
/** Reset a struct timeval pointed to by number to zero. */
bool ov_data_timeval_clear(void *number);
/** Copy a struct timeval pointed to by number into destination. */
void *ov_data_timeval_copy(void **destination, const void *number);
/** Dump a struct timeval pointed to by number to stream. */
bool ov_data_timeval_dump(FILE *stream, const void *number);
/** Return the standard ov_data_function callbacks for heap-allocated struct timeval values. */
ov_data_function ov_data_timeval_data_functions(void);

/** Free a generic heap-allocated pointer via free() and return NULL. */
void *ov_data_pointer_free(void *data);

/*
 *      ------------------------------------------------------------------------
 *
 *      Standard free
 *
 *      ------------------------------------------------------------------------
 */
/** free() with the signature of OV_DATA_FREE. @returns NULL */
void *ov_data_function_wrapper_free(void *ptr);

/*
 *      ------------------------------------------------------------------------
 *
 *      Additional helper
 *
 *      ------------------------------------------------------------------------
 */

/**
        Create an allocated struct for ov_data_functions and fill
        the struct using a custom function.
*/
ov_data_function *
    ov_data_function_allocated(ov_data_function (*function_fill_struct)(void));


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_data_function_h */
