/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_error_codes.h
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-06-05

        @ingroup        ov_error_codes

        @brief          Definition of ov_error_codes.

        ------------------------------------------------------------------------
*/
#ifndef ov_error_codes_h
#define ov_error_codes_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Error code OV_ERROR_IS_CRITICAL. */
#define OV_ERROR_IS_CRITICAL(error_code)                                       \
    ((OV_ERROR_NON_CRITICAL > error_code) ||                                   \
     (OV_ERROR_NON_CRITICAL_END < error_code))

#define OV_ERROR_NOERROR 0 /**< Error code OV_ERROR_NOERROR. */
#define OV_ERROR_NO_ERROR OV_ERROR_NOERROR /**< Error code OV_ERROR_NO_ERROR. */

#define OV_ERROR_FUNCTION_INPUT "function input error" /**< Error code OV_ERROR_FUNCTION_INPUT. */

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERAL ERRORS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_CODE 42 /**< Error code OV_ERROR_CODE. */
#define OV_ERROR_DESC "some error" /**< Error description "some error". */

#define OV_ERROR_CODE_UNKNOWN 998 /**< Error code OV_ERROR_CODE_UNKNOWN. */
#define OV_ERROR_DESC_UNKNOWN "unknown" /**< Error description "unknown". */

#define OV_ERROR_CODE_UNKNOWN_EVENT_ERROR 999 /**< Error code OV_ERROR_CODE_UNKNOWN_EVENT_ERROR. */
#define OV_ERROR_DESC_UNKNOWN_EVENT_ERROR "unknown event" /**< Error description "unknown event". */

#define OV_ERROR_CODE_PROCESSING_ERROR 1000 /**< Error code OV_ERROR_CODE_PROCESSING_ERROR. */
#define OV_ERROR_DESC_PROCESSING_ERROR "server processing error" /**< Error description "server processing error". */

#define OV_ERROR_CODE_INPUT_ERROR 1001 /**< Error code OV_ERROR_CODE_INPUT_ERROR. */
#define OV_ERROR_DESC_INPUT_ERROR "input error" /**< Error description "input error". */

/* 1002 is the value of OV_ERROR_CODE_MAX_ERROR, too, and 1004 the one of
 * OV_ERROR_CODE_INTERFACE_UNKNOWN_ERROR. Clients know the values, so they stay:
 * the description tells which one it is. */
#define OV_ERROR_CODE_SIGNALING_ERROR 1002 /**< Error code OV_ERROR_CODE_SIGNALING_ERROR. */
#define OV_ERROR_DESC_SIGNALING_ERROR "signaling error" /**< Error description "signaling error". */

#define OV_ERROR_CODE_COMMS_ERROR 1004 /**< Error code OV_ERROR_CODE_COMMS_ERROR. */
#define OV_ERROR_DESC_COMMS_ERROR "communication error" /**< Error description "communication error". */

#define OV_ERROR_CODE_NOT_IMPLEMENTED 9999 /**< Error code OV_ERROR_CODE_NOT_IMPLEMENTED. */
#define OV_ERROR_DESC_NOT_IMPLEMENTED "not implemented yet" /**< Error description "not implemented yet". */

#define OV_ERROR_CODE_MAX_ERROR 1002 /**< Error code OV_ERROR_CODE_MAX_ERROR. */
#define OV_ERROR_DESC_MAX_ERROR "max items reached" /**< Error description "max items reached". */

#define OV_ERROR_CODE_NOT_ENABLED_ERROR 1003 /**< Error code OV_ERROR_CODE_NOT_ENABLED_ERROR. */
#define OV_ERROR_DESC_NOT_ENABLED_ERROR "not enabled" /**< Error description "not enabled". */

#define OV_ERROR_CODE_INTERFACE_UNKNOWN_ERROR 1004 /**< Error code OV_ERROR_CODE_INTERFACE_UNKNOWN_ERROR. */
#define OV_ERROR_DESC_INTERFACE_UNKNOWN_ERROR "interface unknown" /**< Error description "interface unknown". */

#define OV_ERROR_CODE_WITHDRAW_ERROR 1005 /**< Error code OV_ERROR_CODE_WITHDRAW_ERROR. */
#define OV_ERROR_DESC_WITHDRAW_ERROR "withdraw input error" /**< Error description "withdraw input error". */

#define OV_ERROR_CODE_UNKOWN_ERROR 1006 /**< Error code OV_ERROR_CODE_UNKOWN_ERROR. */
#define OV_ERROR_DESC_UNKOWN_ERROR "unknown" /**< Error description "unknown". */

#define OV_ERROR_CODE_CONNECTION_LOST 1007 /**< Error code OV_ERROR_CODE_CONNECTION_LOST. */
#define OV_ERROR_DESC_CONNECTION_LOST "connection lost" /**< Error description "connection lost". */

#define OV_ERROR_CODE_PARAMETER_ERROR 1008 /**< Error code OV_ERROR_CODE_PARAMETER_ERROR. */
#define OV_ERROR_DESC_PARAMETER_ERROR "parameter missing" /**< Error description "parameter missing". */

#define OV_ERROR_CODE_ALREADY_SET 1009 /**< Error code OV_ERROR_CODE_ALREADY_SET. */
#define OV_ERROR_DESC_ALREADY_SET "already set" /**< Error description "already set". */

#define OV_ERROR_CODE_INACTIVE 1010 /**< Error code OV_ERROR_CODE_INACTIVE. */
#define OV_ERROR_DESC_INACTIVE "inactive" /**< Error description "inactive". */

#define OV_ERROR_CODE_NOT_FOUND_ERROR 1011 /**< Error code OV_ERROR_CODE_NOT_FOUND_ERROR. */
#define OV_ERROR_DESC_NOT_FOUND_ERROR "not found" /**< Error description "not found". */
#define OV_ERROR_CODE_NOT_FOUND OV_ERROR_CODE_NOT_FOUND_ERROR /**< Error code OV_ERROR_CODE_NOT_FOUND. */
#define OV_ERROR_DESC_NOT_FOUND OV_ERROR_DESC_NOT_FOUND_ERROR /**< Error description OV_ERROR_DESC_NOT_FOUND_ERROR. */

#define OV_ERROR_CODE_NOT_A_RESPONSE 1234 /**< Error code OV_ERROR_CODE_NOT_A_RESPONSE. */
#define OV_ERROR_DESC_NOT_A_RESPONSE "not a response" /**< Error description "not a response". */

/*
 *      ------------------------------------------------------------------------
 *
 *      SESSION SPECIFIC ERRORS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_CODE_SESSION_CREATE 2000 /**< Error code OV_ERROR_CODE_SESSION_CREATE. */
#define OV_ERROR_DESC_SESSION_CREATE "failed to create a session" /**< Error description "failed to create a session". */

#define OV_ERROR_CODE_SESSION_DELETE 2001 /**< Error code OV_ERROR_CODE_SESSION_DELETE. */
#define OV_ERROR_DESC_SESSION_DELETE "failed to delete a session" /**< Error description "failed to delete a session". */

#define OV_ERROR_CODE_SESSION_UNKNOWN 2002 /**< Error code OV_ERROR_CODE_SESSION_UNKNOWN. */
#define OV_ERROR_DESC_SESSION_UNKNOWN "session unknown" /**< Error description "session unknown". */

#define OV_ERROR_CODE_STREAM_UNKNOWN 2003 /**< Error code OV_ERROR_CODE_STREAM_UNKNOWN. */
#define OV_ERROR_DESC_STREAM_UNKNOWN "stream unknown" /**< Error description "stream unknown". */

#define OV_ERROR_CODE_DESTINATION_UNKNOWN 2004 /**< Error code OV_ERROR_CODE_DESTINATION_UNKNOWN. */
#define OV_ERROR_DESC_DESTINATION_UNKNOWN "destination unknown" /**< Error description "destination unknown". */

#define OV_ERROR_CODE_CANDIDATE_PROCESSING 2005 /**< Error code OV_ERROR_CODE_CANDIDATE_PROCESSING. */
#define OV_ERROR_DESC_CANDIDATE_PROCESSING "candidate processing" /**< Error description "candidate processing". */

#define OV_ERROR_CODE_SESSION_UPDATE 2006 /**< Error code OV_ERROR_CODE_SESSION_UPDATE. */
#define OV_ERROR_DESC_SESSION_UPDATE "session update" /**< Error description "session update". */

#define OV_ERROR_CODE_SESSION_CANCELLED 2010 /**< Error code OV_ERROR_CODE_SESSION_CANCELLED. */
#define OV_ERROR_DESC_SESSION_CANCELLED "session cancelled by peer" /**< Error description "session cancelled by peer". */

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIGURATION ERRORS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_CODE_CONFIG_ERROR 3000 /**< Error code OV_ERROR_CODE_CONFIG_ERROR. */
#define OV_ERROR_DESC_CONFIG_ERROR "configuration error" /**< Error description "configuration error". */

#define OV_ERROR_CODE_MEDIA_CONFIG_ERROR 3001 /**< Error code OV_ERROR_CODE_MEDIA_CONFIG_ERROR. */
#define OV_ERROR_DESC_MEDIA_CONFIG_ERROR "media configuration error" /**< Error description "media configuration error". */

#define OV_ERROR_CODE_SESSION_CONFIG_ERROR 3002 /**< Error code OV_ERROR_CODE_SESSION_CONFIG_ERROR. */
#define OV_ERROR_DESC_SESSION_CONFIG_ERROR "session configuration error" /**< Error description "session configuration error". */

#define OV_ERROR_CODE_TYPE_ERROR 3003 /**< Error code OV_ERROR_CODE_TYPE_ERROR. */
#define OV_ERROR_DESC_TYPE_ERROR "type error" /**< Error description "type error". */

#define OV_ERROR_CODE_SOCKET_CREATE_ERROR 3004 /**< Error code OV_ERROR_CODE_SOCKET_CREATE_ERROR. */
#define OV_ERROR_DESC_SOCKET_CREATE_ERROR "socket create error" /**< Error description "socket create error". */

/*
 *      ------------------------------------------------------------------------
 *
 *      DECODE ERRORS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_CODE_SDP_DECODE 4000 /**< Error code OV_ERROR_CODE_SDP_DECODE. */
#define OV_ERROR_DESC_SDP_DECODE "failed to decode SDP" /**< Error description "failed to decode SDP". */

#define OV_ERROR_CODE_SDP_ENCODE 4001 /**< Error code OV_ERROR_CODE_SDP_ENCODE. */
#define OV_ERROR_DESC_SDP_ENCODE "failed to encode SDP" /**< Error description "failed to encode SDP". */

#define OV_ERROR_CODE_JSON_DECODE 4002 /**< Error code OV_ERROR_CODE_JSON_DECODE. */
#define OV_ERROR_DESC_JSON_DECODE "failed to decode JSON" /**< Error description "failed to decode JSON". */

#define OV_ERROR_CODE_JSON_ENCODE 4003 /**< Error code OV_ERROR_CODE_JSON_ENCODE. */
#define OV_ERROR_DESC_JSON_ENCODE "failed to encode JSON" /**< Error description "failed to encode JSON". */

#define OV_ERROR_CODE_CANDIDATE_DECODE 4004 /**< Error code OV_ERROR_CODE_CANDIDATE_DECODE. */
#define OV_ERROR_DESC_CANDIDATE_DECODE "failed to decode ICE candidate" /**< Error description "failed to decode ICE candidate". */

#define OV_ERROR_CODE_JSON_INCOMPLETE 4005 /**< Error code OV_ERROR_CODE_JSON_INCOMPLETE. */
#define OV_ERROR_DESC_JSON_INCOMPLETE "JSON is incomplete" /**< Error description "JSON is incomplete". */

#define OV_ERROR_CODE_CODEC_ERROR 4006 /**< Error code OV_ERROR_CODE_CODEC_ERROR. */
#define OV_ERROR_DESC_CODEC_ERROR "unsupported codec" /**< Error description "unsupported codec". */

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATION ERRORS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_CODE_AUTH 5000 /**< Error code OV_ERROR_CODE_AUTH. */
#define OV_ERROR_DESC_AUTH "authentication or authorization failed" /**< Error description "authentication or authorization failed". */

#define OV_ERROR_CODE_AUTH_SWTICH_ROLE 5001 /**< Error code OV_ERROR_CODE_AUTH_SWTICH_ROLE. */
#define OV_ERROR_DESC_AUTH_SWITCH_ROLE "switch role failed" /**< Error description "switch role failed". */

#define OV_ERROR_CODE_ALREADY_AUTHENTICATED 5002 /**< Error code OV_ERROR_CODE_ALREADY_AUTHENTICATED. */
#define OV_ERROR_DESC_ALREADY_AUTHENTICATED "already authenticated" /**< Error description "already authenticated". */

#define OV_ERROR_CODE_NOT_AUTHENTICATED 5003 /**< Error code OV_ERROR_CODE_NOT_AUTHENTICATED. */
#define OV_ERROR_DESC_NOT_AUTHENTICATED "user not authenticated" /**< Error description "user not authenticated". */

#define OV_ERROR_CODE_AUTH_PERMISSION 5004 /**< Error code OV_ERROR_CODE_AUTH_PERMISSION. */
#define OV_ERROR_DESC_AUTH_PERMISSION "permission error" /**< Error description "permission error". */

#define OV_ERROR_CODE_AUTH_LDAP_USED 5005 /**< Error code OV_ERROR_CODE_AUTH_LDAP_USED. */
#define OV_ERROR_DESC_AUTH_LDAP_USED "ldap used cannot change values" /**< Error description "ldap used cannot change values". */

/** Too many logins are checked at the same time: neither checked nor counted,
 * the client may try again within seconds. */
#define OV_ERROR_CODE_AUTH_BUSY 5006
#define OV_ERROR_DESC_AUTH_BUSY "too many logins at the same time, try again" /**< Error description "too many logins at the same time, try again". */

/** Too many requests of one kind by the user within a short time. */
#define OV_ERROR_CODE_AUTH_RATE 5008
#define OV_ERROR_DESC_AUTH_RATE "too many requests, try again later" /**< Error description "too many requests, try again later". */

/** The password could not be checked, e.g. as the LDAP server is gone. */
#define OV_ERROR_CODE_AUTH_NOT_CHECKED 5007
#define OV_ERROR_DESC_AUTH_NOT_CHECKED "the password could not be checked, try again later" /**< Error description "the password could not be checked, try again later". */

/*
 *      ------------------------------------------------------------------------
 *
 *      BACKEND ERRORS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_CODE_LIFETIME 6000 /**< Error code OV_ERROR_CODE_LIFETIME. */
#define OV_ERROR_DESC_LIFETIME "lifetime ended" /**< Error description "lifetime ended". */

#define OV_ERROR_CODE_DELETE 6001 /**< Error code OV_ERROR_CODE_DELETE. */
#define OV_ERROR_DESC_DELETE "deleted" /**< Error description "deleted". */

#define OV_ERROR_CODE_INCOMPLETE 6002 /**< Error code OV_ERROR_CODE_INCOMPLETE. */
#define OV_ERROR_DESC_INCOMPLETE "incomplete" /**< Error description "incomplete". */

#define OV_ERROR_CODE_LOST 6003 /**< Error code OV_ERROR_CODE_LOST. */
#define OV_ERROR_DESC_LOST "lost resource" /**< Error description "lost resource". */

/*
 *      ------------------------------------------------------------------------
 *
 *      OTHER
 *
 *      ------------------------------------------------------------------------
 */

#define OV_ERROR_INTERNAL_SERVER 10000 /**< Error code OV_ERROR_INTERNAL_SERVER. */
#define OV_ERROR_DESC_INTERNAL_SERVER "Serious unspecified internal error" /**< Error description "Serious unspecified internal error". */

#define OV_ERROR_NO_RESOURCE 10010 /**< Error code OV_ERROR_NO_RESOURCE. */
#define OV_ERROR_DESC_NO_RESOURCE "No more resources" /**< Error description "No more resources". */

#define OV_ERROR_UNKNOWN_USER 10011 /**< Error code OV_ERROR_UNKNOWN_USER. */
#define OV_ERROR_DESC_UNKNOWN_USER "Unknown user" /**< Error description "Unknown user". */

#define OV_ERROR_UNKNOWN_LOOP 10012 /**< Error code OV_ERROR_UNKNOWN_LOOP. */
#define OV_ERROR_CODE_UNKNOWN_LOOP OV_ERROR_UNKNOWN_LOOP /**< Error code OV_ERROR_CODE_UNKNOWN_LOOP. */
#define OV_ERROR_DESC_UNKNOWN_LOOP "Unknown loop" /**< Error description "Unknown loop". */

#define OV_ERROR_UNKNOWN_RECORDER 10013 /**< Error code OV_ERROR_UNKNOWN_RECORDER. */
#define OV_ERROR_DESC_UNKNOWN_RECORDER "Unknown recorder" /**< Error description "Unknown recorder". */

#define OV_ERROR_ALREADY_ACQUIRED 10014 /**< Error code OV_ERROR_ALREADY_ACQUIRED. */
#define OV_ERROR_DESC_ALREADY_ACQUIRED "Resource already acquired" /**< Error description "Resource already acquired". */

#define OV_ERROR_NOT_RECORDING 10020 /**< Error code OV_ERROR_NOT_RECORDING. */
#define OV_ERROR_DESC_NOT_RECORDING "Currently not recording" /**< Error description "Currently not recording". */

#define OV_ERROR_TIMEOUT 20001 /**< Error code OV_ERROR_TIMEOUT. */
#define OV_ERROR_DESC_TIMEOUT "Run into timeout" /**< Error description "Run into timeout". */

#define OV_ERROR_UNTERMINATED 30001 /**< Error code OV_ERROR_UNTERMINATED. */
#define OV_ERROR_DESC_UNTERMINATED "Unterminated message received" /**< Error description "Unterminated message received". */

#define OV_ERROR_MALFORMED_REQUEST 30010 /**< Error code OV_ERROR_MALFORMED_REQUEST. */
#define OV_ERROR_DESC_MALFORMED_REQUEST "Request is malformed" /**< Error description "Request is malformed". */

#define OV_ERROR_BAD_ARG 30020 /**< Error code OV_ERROR_BAD_ARG. */
#define OV_ERROR_DESC_BAD_ARG "Bad argument" /**< Error description "Bad argument". */

#define OV_ERROR_INVALID_RESULT 30030 /**< Error code OV_ERROR_INVALID_RESULT. */
#define OV_ERROR_DESC_INVALID_RESULT "Result is invalid" /**< Error description "Result is invalid". */

#define OV_ERROR_AUDIO_IO 40100 /**< Error code OV_ERROR_AUDIO_IO. */
#define OV_ERROR_DESC_AUDIO_IO "Audio hardware I/O error" /**< Error description "Audio hardware I/O error". */

#define OV_ERROR_AUDIO_UNDERRUN 40110 /**< Error code OV_ERROR_AUDIO_UNDERRUN. */
#define OV_ERROR_DESC_AUDIO_UNDERRUN "Audio hardware buffer underflow" /**< Error description "Audio hardware buffer underflow". */

/*****************************************************************************
             TRY-AGAIN errors - resources temporarily not available
 ****************************************************************************/

#define OV_ERROR_NON_CRITICAL 50000 /**< Start of non-critical error code range. */

#define OV_ERROR_TRY_AGAIN 51000 /**< Error code OV_ERROR_TRY_AGAIN. */
#define OV_ERROR_DESC_TRY_AGAIN "Could not be done. Try again" /**< Error description "Could not be done. Try again". */

#define OV_ERROR_SAME_RESOURCE 51100 /**< Error code OV_ERROR_SAME_RESOURCE. */
#define OV_ERROR_DESC_SAME_RESOURCE "Resource with same ID already there" /**< Error description "Resource with same ID already there". */

#define OV_ERROR_TABLE_FULL 52010 /**< Error code OV_ERROR_TABLE_FULL. */
/** Error description "Translation cannot be added. Translation table full". */
#define OV_ERROR_DESC_TABLE_FULL                                               \
    "Translation cannot be added. Translation table full"

#define OV_ERROR_ALREADY_IN_STATE 58000 /**< Error code OV_ERROR_ALREADY_IN_STATE. */
#define OV_ERROR_DESC_ALREADY_IN_STATE "System already in desired state" /**< Error description "System already in desired state". */

#define OV_ERROR_NON_CRITICAL_END 59000 /**< Error code OV_ERROR_NON_CRITICAL_END. */


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_error_codes_h */
