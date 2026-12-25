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
        @file           ov_vocs_env.h
        @author         Markus Töpfer

        @date           2024-01-10


        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_env_h
#define ov_vocs_env_h

#include <ov_value/ov_value.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Callback environment providing socket close and send operations for VOCS handlers. */
typedef struct ov_vocs_env {

    void *userdata; /**< Opaque userdata pointer passed to close and send callbacks */

    bool (*close)(void *userdata, int socket);                     /**< Close the connection associated with socket */
    bool (*send)(void *userdata, int socket, const ov_value *msg); /**< Send a JSON/value message over socket */

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);

} ov_vocs_env;


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_env_h */
