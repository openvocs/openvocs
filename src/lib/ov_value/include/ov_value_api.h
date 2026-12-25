/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_value_api.h
        @author         Markus Töpfer

        @date           2021-02-04

        This API defines the general JSON API used within openvocs and provides
        some standard functions for this API.

        In addition API keys as well as EVENT keys SHOULD be defined here for
        generic events and in some actual implementation for the custom events
        of the implementation.

        e.g. voice client API events SHOULD be defined in some voice client api
             mixer events SHOULD be defined in some mixer API
             ...

        Standard message format:

            {
                "event"    : "name",
                "uuid"     : "080c1f1c-c457-44c8-82a3-8b6973558369",
                "type"     : "unicast",
                "version"  : 1,

                "request"  : { ... },
                "response" : { ... },
                "error"    : { ... }
            }


        ------------------------------------------------------------------------
*/
#ifndef ov_value_api_h
#define ov_value_api_h

#include "ov_value.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_VALUE_API_KEY_EVENT "event"     /**< JSON key for the event name. */
#define OV_VALUE_API_KEY_UUID "uuid"       /**< JSON key for the message UUID. */
#define OV_VALUE_API_KEY_TYPE "type"       /**< JSON key for the message delivery type. */
#define OV_VALUE_API_KEY_VERSION "version" /**< JSON key for the API version. */

#define OV_VALUE_API_KEY_REQUEST "request"     /**< JSON key for the echoed request object. */
#define OV_VALUE_API_KEY_RESPONSE "response"   /**< JSON key for the response payload object. */
#define OV_VALUE_API_KEY_PARAMETER "parameter" /**< JSON key for the request parameter object. */

#define OV_VALUE_API_KEY_ERROR "error"             /**< JSON key for the error object. */
#define OV_VALUE_API_KEY_CODE "code"               /**< JSON key for the numeric error code. */
#define OV_VALUE_API_KEY_DESCRIPTION "description" /**< JSON key for the error description string. */

#define OV_VALUE_API_KEY_CLIENT "client"   /**< JSON key for the client identifier. */
#define OV_VALUE_API_KEY_CHANNEL "channel" /**< JSON key for the channel identifier. */
#define OV_VALUE_API_KEY_PATH "path"       /**< JSON key for a resource path. */

#define OV_VALUE_API_KEY_SALT "salt"         /**< JSON key for the password salt. */
#define OV_VALUE_API_KEY_ID "id"             /**< JSON key for a generic identifier. */
#define OV_VALUE_API_KEY_USER "user"         /**< JSON key for the username. */
#define OV_VALUE_API_KEY_ROLE "role"         /**< JSON key for the role identifier. */
#define OV_VALUE_API_KEY_PASSWORD "password" /**< JSON key for the password field. */

#define OV_VALUE_API_KEY_TIMESTAMP "timestamp" /**< JSON key for the message timestamp. */

#define OV_VALUE_API_PING "ping"     /**< Event name for ping keepalive requests. */
#define OV_VALUE_API_PONG "pong"     /**< Event name for pong keepalive responses. */
#define OV_VALUE_API_LOGOUT "logout" /**< Event name for client logout. */

#define OV_VALUE_API_LOGIN "login"               /**< Event name for user login. */
#define OV_VALUE_API_AUTHENTICATE "authenticate" /**< Alternative event name for login authentication. */

#define OV_VALUE_API_UPDATE_LOGIN "extend_login_session" /**< Event name for extending a login session. */

#define OV_VALUE_API_AUTHORISE "authorise" /**< Event name for role authorisation. */
#define OV_VALUE_API_AUTHORIZE "authorize" /**< Alternative spelling event name for role authorisation. */

#define OV_VALUE_API_PERMISSION "permission" /**< Event name for loop permission queries. */

#define OV_VALUE_API_USER_ROLES "db_get_user_roles"         /**< Event name to fetch roles for a user. */
#define OV_VALUE_API_USER_LOOPS "db_get_user_loops"         /**< Event name to fetch loops for a user. */
#define OV_VALUE_API_ROLE_LOOPS "db_get_role_loops"         /**< Event name to fetch loops for a role. */
#define OV_VALUE_API_ADMIN_PROJECTS "db_get_admin_projects" /**< Event name to fetch projects administered by a user. */
#define OV_VALUE_API_ADMIN_DOMAINS "db_get_admin_domains"   /**< Event name to fetch domains administered by a user. */

#define OV_VALUE_API_SET_LAYOUT "db_set_layout" /**< Event name to save a UI layout. */
#define OV_VALUE_API_GET_LAYOUT "db_get_layout" /**< Event name to retrieve a UI layout. */

#define OV_VALUE_API_DELETE "db_delete"                   /**< Event name to delete a database entity. */
#define OV_VALUE_API_CREATE "db_create"                   /**< Event name to create a database entity. */
#define OV_VALUE_API_UPDATE "db_update"                   /**< Event name to update a database entity. */
#define OV_VALUE_API_GET "db_get"                         /**< Event name to retrieve a database entity. */
#define OV_VALUE_API_GET_KEY "db_get_key"                 /**< Event name to retrieve a database key. */
#define OV_VALUE_API_UPDATE_KEY "db_update_key"           /**< Event name to update a database key. */
#define OV_VALUE_API_DELETE_KEY "db_delete_key"           /**< Event name to delete a database key. */
#define OV_VALUE_API_UPDATE_PASSWORD "db_update_password" /**< Event name to update a user password. */

#define OV_VALUE_API_LDAP_IMPORT "client_ldap_import" /**< Event name to import users via LDAP. */

#define OV_VALUE_API_REGISTER "register" /**< Event name for component registration. */
#define OV_VALUE_API_MEDIA "media"       /**< Event name for media negotiation. */

#define OV_VALUE_API_SWITCH_LOOP_STATE "client_switch_loop_state"   /**< Event name to switch a client's loop state. */
#define OV_VALUE_API_SWITCH_LOOP_VOLUME "client_switch_loop_volume" /**< Event name to change a client's loop volume. */
#define OV_VALUE_API_TALKING "client_talking"                       /**< Event name to report client talking state. */
#define OV_VALUE_API_MERGE_LOOPS "merge_loops"                      /**< Event name to merge two loops. */
#define OV_VALUE_API_UNMERGE_LOOPS "unmerge_loops"                  /**< Event name to end a merge of loops. */
#define OV_VALUE_API_IS_MODULE_ENABLED "is_module_enabled"          /**< Event name to ask whether a module (plugin) of the vocs is loaded. */
#define OV_VALUE_API_LOOP_MERGES "loop_merges"                      /**< Event name to get, and to be told, the merges of loops. */

#define OV_VALUE_API_STATE_MIXER "monitor_state_mixer"             /**< Event name to query mixer state. */
#define OV_VALUE_API_STATE_CONNECTIONS "monitor_state_connections" /**< Event name to query connection state. */
#define OV_VALUE_API_STATE_SESSION "monitor_state_session"         /**< Event name to query session state. */

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Return true if val is an event message whose event name equals event. */
bool ov_value_api_event_is(const ov_value *val, const char *event);

/** Return the event name string from val, or NULL if absent. */
const char *ov_value_api_get_event(const ov_value *val);
/** Return the UUID string from val, or NULL if absent. */
const char *ov_value_api_get_uuid(const ov_value *val);
/** Return the delivery type string from val, or NULL if absent. */
const char *ov_value_api_get_type(const ov_value *val);
/** Return the channel string from val, or NULL if absent. */
const char *ov_value_api_get_channel(const ov_value *val);
/** Return the numeric API version from val, or 0 if absent. */
double ov_value_api_get_version(const ov_value *val);

/** Return the error object from val, or NULL if absent. */
ov_value *ov_value_api_get_error(const ov_value *val);
/** Return the request object from val, or NULL if absent. */
ov_value *ov_value_api_get_request(const ov_value *val);
/** Return the response object from val, or NULL if absent. */
ov_value *ov_value_api_get_response(const ov_value *val);
/** Return the parameter object from val, or NULL if absent. */
ov_value *ov_value_api_get_parameter(const ov_value *val);

/** Attach an error object with code and description to msg. */
bool ov_value_api_add_error(ov_value *msg, uint64_t code,
                            const char *desc);

/** Extract the error code (see ov_value_api_get_error_code) and description from
 *  val into code and desc. */
bool ov_value_api_get_error_parameter(const ov_value *val, uint64_t *code,
                                      const char **desc);

/** Return the numeric error code from val, or 0 if there is no error: no
 *  "error", an empty one (null, false, "", {}, []), or one with the code 0.
 *  An error without a valid code (none, no number, negative, too big) is
 *  OV_ERROR_CODE_PROCESSING_ERROR. */
uint64_t ov_value_api_get_error_code(const ov_value *val);
/** Return the error description string from val, or NULL if none is present. */
const char *ov_value_api_get_error_desc(const ov_value *val);

/** Set the event name string on val. */
bool ov_value_api_set_event(ov_value *val, const char *str);
/** Set the UUID string on val. */
bool ov_value_api_set_uuid(ov_value *val, const char *str);
/** Set the delivery type string on val. */
bool ov_value_api_set_type(ov_value *val, const char *str);
/** Set the channel string on val. */
bool ov_value_api_set_channel(ov_value *val, const char *str);
/** Set the numeric API version on val. */
bool ov_value_api_set_version(ov_value *val, double version);
/** Create and attach an empty parameter object to val and return it. */
ov_value *ov_value_api_set_parameter(ov_value *val);

/** Set the current UTC timestamp string on val. */
bool ov_value_api_set_current_timestamp(ov_value *val);

/*----------------------------------------------------------------------------*/

/**
        Create a standard event message.

        {
                "event"    : "name",
                "uuid"     : "080c1f1c-c457-44c8-82a3-8b6973558369",
                "type"     : "unicast",
                "version"  : 1
        }

        @param name     event key to be set
        @param uuid     (optional) uuid string to be set
        @param version  (optional) version to be set

*/
ov_value *ov_value_api_message_create(const char *name, const char *uuid,
                                           double version);

/*----------------------------------------------------------------------------*/

/**
        Create a standard success response from an input event.

        The input will be copied to request, the event name will be copied from
        input and the response will be empty.

        {
                "event"         : "name",
                "request"       : { ... },
                "response"      : { }
        }

        @param input    input event
*/
ov_value *ov_value_api_create_success_response(const ov_value *input);

/*----------------------------------------------------------------------------*/

/**
        Create a standard error response from an input event.

        The input will be copied to request, the event name will be copied from
        input and the response will be empty.

        {
                "event"         : "name",
                "request"       : { ... },
                "response"      : { },
                "error"   :
                {
                        "code"        : 100,
                        "description" : "some description"
                }
        }

        @param input    input event
        @param code     (optional) error code to set
        @param desc     (optional) error description to set
*/
ov_value *ov_value_api_create_error_response(const ov_value *input,
                                                  uint64_t code,
                                                  const char *desc);

/*----------------------------------------------------------------------------*/

/**
        Create a standard error without an input event.

        The input will be copied to request, the event name will be copied from
        input and the response will be empty.

        {
                "error"   :
                {
                        "code"        : 100,
                        "description" : "some description"
                }
        }

        @param code     (optional) error code to set
        @param desc     (optional) error description to set
*/
ov_value *ov_value_api_create_error(uint64_t code, const char *desc);

/*----------------------------------------------------------------------------*/

/**
        Create a standard error without an input event.

        {
            "code"        : 100,
            "description" : "some description"
        }

        @param code     (optional) error code to set
        @param desc     (optional) error description to set
*/
ov_value *ov_value_api_create_error_code(uint64_t code, const char *desc);

/*
 *      ------------------------------------------------------------------------
 *
 *      COMMON API EVENT MESSAGES
 *
 *      ------------------------------------------------------------------------
 */

/** Create a standard ping event message. */
ov_value *ov_value_api_create_ping(void);
/** Create a standard pong event message. */
ov_value *ov_value_api_create_pong(void);

/** Create a JSON object containing a path parameter. */
ov_value *ov_value_api_create_path(const char *path);
/** Extract the path string from an event message or parameter object. */
const char *ov_value_api_get_path(const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_value_api_h */
