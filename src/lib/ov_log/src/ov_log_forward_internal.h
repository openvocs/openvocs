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
        @file           ov_log_forward_internal.h
        @author         Markus Töpfer

        @date           2026-12-13

        @brief          The part of ov_log_forward used by ov_log.

        ------------------------------------------------------------------------
*/
#ifndef ov_log_forward_internal_h
#define ov_log_forward_internal_h

#include "../include/ov_log_forward.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/** True if a message of the calling thread has to be queued. */
bool ov_log_i_forward_wanted(ov_log_level level);

/** Queue a message. Counted as lost if there is no memory for it. */
void ov_log_i_forward(ov_log_level level, char const *file,
                      char const *function, size_t line, char const *text);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_log_forward_internal_h */
