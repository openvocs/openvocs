/***
        ------------------------------------------------------------------------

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

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_app_protocol.h
        @author         Markus Töpfer
        @date           2026-12-22


        @brief          Version of the messages between the services

        The daemons (vocs, mixers, proxies, ...) and the control may be of
        different versions, e.g. during an update:

        - within a major version of the protocol messages, and fields of them,
          are added only. Nothing is removed or gets another meaning.
        - fields which are not known are ignored
        - a field which was added is optional: without it the receiver does what
          it did before
        - an event which is not known is answered with an error, or ignored

        A daemon tells its version with "register", an optional field:

            { "event" : "register", "parameter" : {
                "protocol_version" : "1.0", ... } }

        The receiver logs a version other than its own. It refuses none. Daemons
        before 4.8.0 tell none.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_protocol_h
#define ov_app_protocol_h

#include <ov_value/ov_value.h>

#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Key of the version in the parameter of a "register" */
#define OV_APP_PROTOCOL_KEY "protocol_version"
/** Changed if a message gets another meaning, or is removed */
#define OV_APP_PROTOCOL_MAJOR 1
/** Changed if messages or fields are added */
#define OV_APP_PROTOCOL_MINOR 0

/*----------------------------------------------------------------------------*/

/** Version of a service compared with the own one. */
typedef enum ov_app_protocol_result {

    OV_APP_PROTOCOL_NONE = 0,      /**< Not told, or no version. */
    OV_APP_PROTOCOL_SAME,          /**< The same one. */
    OV_APP_PROTOCOL_MINOR_DIFFERS, /**< Another minor version. */
    OV_APP_PROTOCOL_MAJOR_DIFFERS  /**< Another major version. */

} ov_app_protocol_result;

/*----------------------------------------------------------------------------*/

/** Set the version of this service in the parameter of a "register".

    @returns false if it cannot be set: the register is to be sent anyway */
bool ov_app_protocol_set(ov_value *parameter);

/*----------------------------------------------------------------------------*/

/** Compare the version of a "register" received with the one of this service,
    and log it if it differs.

    @param input    the event received
    @param type     of who sent it, for the log
    @param socket   it was received at, for the log */
ov_app_protocol_result ov_app_protocol_check(const ov_value *input,
                                             const char *type, int socket);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_app_protocol_h */
