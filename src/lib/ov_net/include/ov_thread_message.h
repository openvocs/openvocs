/***

Copyright   2018        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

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

     \file               ov_thread_message.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-29

 **/
/*---------------------------------------------------------------------------*/

#ifndef ov_thread_message_h
#define ov_thread_message_h

/*---------------------------------------------------------------------------*/

#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *                             Message structure
 ******************************************************************************/

/** Magic bytes identifying a valid ov_thread_message structure. */
#define OV_THREAD_MESSAGE_MAGIC_BYTES 0x744D

/** Evaluate to true if pointer x is non-NULL and has valid ov_thread_message magic bytes. */
#define OV_THREAD_MESSAGE_VALID(x)                                             \
    ((0 != x) && (x)->magic_bytes == OV_THREAD_MESSAGE_MAGIC_BYTES)

/**
 * Built-in message type tags for ov_thread_message.
 */
typedef enum {

    OV_THREAD_MESSAGE_TYPE_ENSURE_SIGNED_INT_TYPE = -1, /**< Sentinel ensuring a signed underlying enum type. */
    OV_GENERIC_MESSAGE,                                 /**< Standard generic thread message type. */
    OV_THREAD_MESSAGE_START_USER_TYPES                  /**< Starting value for custom user-defined message types. */

} ov_thread_message_type;

/*---------------------------------------------------------------------------*/

/**
 * Basic message format - basically just an int determining the actual message
 * format.
 *
 * Callers put it at the head of their own messages. The layout is frozen: no
 * member is added within version 4.
 */
typedef struct ov_thread_message_struct ov_thread_message;

struct ov_thread_message_struct {

    uint16_t magic_bytes; /**< Magic bytes (OV_THREAD_MESSAGE_MAGIC_BYTES) identifying this message. */

    /**
     * Sub-type to distinguish different thread messages
     * Must be int to ensure enum constants fit in here ...
     */
    int type;

    /**
     * Original message received over signaling connection
     */
    ov_value *json_message;

    /**
     * Hack
     */
    int socket;

    /**
     * Free this message.
     * Prefer ov_thread_message_free() instead of calling this method directly
     */
    ov_thread_message *(*free)(ov_thread_message *);
};

/******************************************************************************
 *
 *  FUNCTIONS
 *
 ******************************************************************************/

/**
 * Create a standard thread message, i.e. a message that does not contain any
 * extensions to the basic ov_thread_message struct.
 * Suitable for pure signaling messages like a 'shutdown' message, whose
 * aim is to trigger a shutdown of the thread pool etc.
 * Provides a default free()-method that frees the attached json value and
 * the message itself.
 */
ov_thread_message *
ov_thread_message_standard_create(ov_thread_message_type type,
                                  ov_value *json_message);

/*----------------------------------------------------------------------------*/

/** Cast a generic pointer to ov_thread_message if valid, else return NULL. */
ov_thread_message *ov_thread_message_cast(void *vptr);

/*---------------------------------------------------------------------------*/

/** Free a thread message via its free callback. Returns NULL on success. */
ov_thread_message *ov_thread_message_free(ov_thread_message *msg);

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_thread_message_h */
