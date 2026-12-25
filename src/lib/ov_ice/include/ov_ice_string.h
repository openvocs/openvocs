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
        @file           ov_ice_string.h
        @author         Markus Toepfer

        @date           2018-05-28

        @ingroup        ov_ice

        @brief          Definition of ICE related strings.

        ------------------------------------------------------------------------
*/
#ifndef ov_ice_string_h
#define ov_ice_string_h

#include <inttypes.h>
#include <ov_sdp/ov_sdp.h>
#include <stdbool.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_ICE_STRING_ACTIVE_PASSIVE "actpass" /**< ICE/SDP string token 'actpass'. */
#define OV_ICE_STRING_ACTIVE "active" /**< ICE/SDP string token 'active'. */
#define OV_ICE_STRING_PASSIVE "passive" /**< ICE/SDP string token 'passive'. */
#define OV_ICE_STRING_INACTIVE "inactive" /**< ICE/SDP string token 'inactive'. */

#define OV_ICE_STRING_CANDIDATE "candidate" /**< ICE/SDP string token 'candidate'. */
/** Event 'end_of_candidates' of the signaling. Not the attribute of SDP: @see OV_ICE_STRING_SDP_END_OF_CANDIDATES */
#define OV_ICE_STRING_END_OF_CANDIDATES "end_of_candidates"
/** SDP attribute 'end-of-candidates' (RFC 8840 8.2). */
#define OV_ICE_STRING_SDP_END_OF_CANDIDATES "end-of-candidates"

#define OV_ICE_STRING_LITE "ice-lite" /**< ICE/SDP string token 'ice-lite'. */
#define OV_ICE_STRING_MISMATCH "ice-mismatch" /**< ICE/SDP string token 'ice-mismatch'. */
#define OV_ICE_STRING_OPTIONS "ice-options" /**< ICE/SDP string token 'ice-options'. */

#define OV_ICE_STRING_USER "ice-ufrag" /**< ICE/SDP string token 'ice-ufrag'. */
#define OV_ICE_STRING_PASS "ice-pwd" /**< ICE/SDP string token 'ice-pwd'. */
#define OV_ICE_STRING_UFRAG "ufrag" /**< ICE/SDP string token 'ufrag'. */
#define OV_ICE_STRING_SDP_MID "sdpMid" /**< ICE/SDP string token 'sdpMid'. */
#define OV_ICE_STRING_SDP_MLINEINDEX "sdpMLineIndex" /**< ICE/SDP string token 'sdpMLineIndex'. */

#define OV_ICE_STRING_ICE1 "ice1" /**< ICE/SDP string token 'ice1'. */
#define OV_ICE_STRING_ICE2 "ice2" /**< ICE/SDP string token 'ice2'. */
#define OV_ICE_STRING_TRICKLE "trickle" /**< ICE/SDP string token 'trickle'. */

#define OV_ICE_STRING_TRICKLE_ICE2 "trickle ice2" /**< ICE/SDP string token 'trickle ice2'. */

#define OV_ICE_STRING_CNAME "cname" /**< ICE/SDP string token 'cname'. */
#define OV_ICE_STRING_INACTIVE "inactive" /**< ICE/SDP string token 'inactive'. */

#define ICE_STRING_TYPE "typ" /**< ICE/SDP string token 'typ'. */
#define ICE_STRING_RADDR "raddr" /**< ICE/SDP string token 'raddr'. */
#define ICE_STRING_RPORT "rport" /**< ICE/SDP string token 'rport'. */

#define ICE_TRANSPORT_UDP "udp" /**< ICE/SDP string token 'udp'. */

#define ICE_STRING_HOST "host" /**< ICE/SDP string token 'host'. */
#define ICE_STRING_SERVER_REFLEXIVE "srflx" /**< ICE/SDP string token 'srflx'. */
#define ICE_STRING_PEER_REFLEXIVE "prflx" /**< ICE/SDP string token 'prflx'. */
#define ICE_STRING_RELAYED "relay" /**< ICE/SDP string token 'relay'. */

/*----------------------------------------------------------------------------*/

/** Fill start[0..length) with random RFC 8445 ice-char characters. */
bool ov_ice_string_fill_random(char *start, size_t length);

/*
 *      ------------------------------------------------------------------------
 *
 *                               GRAMMAR
 *
 *      ------------------------------------------------------------------------
 *
 */

/** Validate RFC 8445 ice-char sequence. */
bool ov_ice_string_is_ice_char(const char *start, size_t length);

/*----------------------------------------------------------------------------*/

/** Validate ICE candidate foundation token. */
bool ov_ice_string_is_foundation(const char *start, size_t length);
/** Validate ICE candidate component-id token. */
bool ov_ice_string_is_component_id(const char *start, size_t length);
/** Validate ICE candidate transport token. */
bool ov_ice_string_is_transport(const char *start, size_t length);
/** Validate ICE candidate transport-extension token. */
bool ov_ice_string_is_transport_extension(const char *start, size_t length);
/** Validate ICE candidate priority token. */
bool ov_ice_string_is_priority(const char *start, size_t length);

/** Validate ICE candidate type token. */
bool ov_ice_string_is_candidate_type(const char *start, size_t length);
/** Return true if start[0..length) equals "host". */
bool ov_ice_string_is_host(const char *start, size_t length);
/** Return true if start[0..length) equals "srflx". */
bool ov_ice_string_is_srflx(const char *start, size_t length);
/** Return true if start[0..length) equals "prflx". */
bool ov_ice_string_is_prflx(const char *start, size_t length);
/** Return true if start[0..length) equals "relay". */
bool ov_ice_string_is_relay(const char *start, size_t length);
/** Validate RFC 4566 / ICE token production. */
bool ov_ice_string_is_token(const char *start, size_t length);

/** Validate ICE candidate connection-address token. */
bool ov_ice_string_is_connection_address(const char *start, size_t length);
/** Validate ICE candidate port token. */
bool ov_ice_string_is_connection_port(const char *start, size_t length);
/** Validate ICE candidate rel-addr token. */
bool ov_ice_string_is_related_address(const char *start, size_t length);
/** Validate ICE candidate rel-port token. */
bool ov_ice_string_is_related_port(const char *start, size_t length);

/** Validate ICE candidate extension attribute name. */
bool ov_ice_string_is_extension_name(const char *start, size_t length);
/** Validate ICE candidate extension attribute value. */
bool ov_ice_string_is_extension_value(const char *start, size_t length);

/*
 *      ------------------------------------------------------------------------
 *
 *                                KEYS
 *
 *      ------------------------------------------------------------------------
 *
 */

/** Return true if start[0..length) equals "ice-lite". */
bool ov_ice_string_is_ice_lite_key(const char *start, size_t length);
/** Return true if start[0..length) equals "ice-mismatch". */
bool ov_ice_string_is_ice_mismatch_key(const char *start, size_t length);
/** Return true if start[0..length) equals "ice-pwd". */
bool ov_ice_string_is_ice_pwd_key(const char *start, size_t length);
/** Return true if start[0..length) equals "ice-ufrag". */
bool ov_ice_string_is_ice_ufrag_key(const char *start, size_t length);
/** Return true if start[0..length) equals "ice-options". */
bool ov_ice_string_is_ice_options_key(const char *start, size_t length);

/** Return true if option is one of the options (separated by spaces) of an
 * ice-options attribute, e.g. "trickle" of "ice2 trickle". */
bool ov_ice_string_has_option(const char *options, const char *option);

/*----------------------------------------------------------------------------*/

/** Validate RFC 8445 ice-pwd value (22..256 ice-chars). */
bool ov_ice_string_is_ice_pwd(const char *start, size_t length);
/** Validate RFC 8445 ice-ufrag value (4..256 ice-chars). */
bool ov_ice_string_is_ice_ufrag(const char *start, size_t length);
/** Validate RFC 8445 ice-option-tag value. */
bool ov_ice_string_is_ice_option_tag(const char *start, size_t length);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_string_h */
