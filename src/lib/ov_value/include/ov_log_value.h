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
        @file           ov_log_value.h
        @author         Markus Töpfer

        @date           2026-12-13

        @brief          Log messages as ov_value.

        ------------------------------------------------------------------------
*/
#ifndef ov_log_value_h
#define ov_log_value_h

#include "ov_value.h"
#include <ov_log/ov_log_forward.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
    @param list     messages of ov_log_forward_take, left to the caller
    @returns an array with an object for each message, NULL without memory:

        {
            "uuid"        : "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11",
            "time"        : "2026-12-13T10:11:12.123456Z",
            "host"        : "some.host",
            "application" : "ov_cc_vocs",
            "pid"         : 4711,
            "level"       : "error",
            "file"        : "ov_vocs.c",
            "function"    : "some_function",
            "line"        : 12,
            "message"     : "some text",
            "origin"      : "user1@192.168.0.7:50123"
        }

    origin is there for messages received from somebody else only, see
    ov_log_forward_add.
*/
ov_value *ov_log_value_from_entries(const ov_log_entry *list);

/**
    Check a message received from somebody else.

    @returns a new object with exactly the keys above (origin only if there is
    one), NULL if value is no such message, or if host or pid are not set
*/
ov_value *ov_log_value_check(const ov_value *value);

/**
    Queue a message received from somebody else, see ov_log_forward_add.

    @param message  checked by ov_log_value_check
    @param origin   who it was received from, replaces the one of message.
                    Required: false for NULL or ""
*/
bool ov_log_value_forward(const ov_value *message, const char *origin);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_log_value_h */
