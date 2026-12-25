/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vocs_json.h
        @author         Markus Töpfer

        @date           2022-07-27


        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_json_h
#define ov_vocs_json_h

#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Return the string value of the "id" member of val, or NULL if absent. */
const char *ov_vocs_json_get_id(const ov_value *val);

/** Set the "id" string member of object val to id. */
bool ov_vocs_json_set_id(ov_value *val, const char *id);

/** Set the "session" string member of object val to id. */
bool ov_vocs_json_set_session_id(ov_value *val, const char *id);

/** Return the string value of the "name" member of val, or NULL if absent. */
const char *ov_vocs_json_get_name(const ov_value *val);

/** Find the domain ID in domains that owns project by pointer identity, or NULL. */
const char *ov_vocs_json_get_domain_id(const ov_value *domains,
                                       const ov_value *project);

/** Return true if user is listed in val["roles"]["admin"]["users"]. */
bool ov_vocs_json_is_admin_user(const ov_value *val, const char *user);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_json_h */
