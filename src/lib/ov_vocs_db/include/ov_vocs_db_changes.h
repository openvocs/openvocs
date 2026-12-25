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
        @file           ov_vocs_db_changes.h
        @author         Markus Töpfer
        @date           2026-12-14

        Differences between two states of the users, roles and loops of a DB
        (OV_VOCS_DB_TYPE_AUTH). A vocs sends its changes to ov_cc this way:
        with the whole DB it would undo whatever was changed at ov_cc, or at
        another vocs, meanwhile.

        Changes are an array, each with the keys down to what was changed. It
        is removed if there is no value:

            [
                { "path" : [ "<domain>", "loops", "<loop>", "name" ],
                  "value" : "some name" },
                { "path" : [ "<domain>", "users", "<user>" ] }
            ]

        See ov_vocs_db_api_apply_changes for the ones of somebody else.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_changes_h
#define ov_vocs_db_changes_h

#include <ov_value/ov_value.h>

#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
    Changes which make now out of old. Objects are compared key by key,
    anything else (arrays too) as a whole. "users", "roles", "loops" and
    "projects" are the same if they are missing or empty: what is within them is
    compared, so others may add something to them at the same time.

    @returns array, empty if both are the same, NULL on error
*/
ov_value *ov_vocs_db_changes_create(const ov_value *old, const ov_value *now);

/**
    Apply changes to data. A change within an object which is gone meanwhile is
    left out, but "users", "roles", "loops" and "projects" are created.

    @returns false if the changes are not valid: data may be changed in part
*/
bool ov_vocs_db_changes_apply(ov_value *data, const ov_value *changes);

/**
    Add the changes next to the ones of list: replaces the ones for the same
    path, or below it. One below another one, e.g. of a domain which is new,
    becomes a part of its value. next is freed in any case.

    @returns false on error, list may have a part of next then
*/
bool ov_vocs_db_changes_add(ov_value *list, ov_value *next);

/**
    Users of old who are gone in now, who are part of another domain or project
    there, or have another password: they are to be logged out.

    @returns array of their ids, NULL on error
*/
ov_value *ov_vocs_db_changes_users(const ov_value *old, const ov_value *now);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_db_changes_h */
